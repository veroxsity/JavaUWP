#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <atomic>
#include <chrono>
#include <thread>

#include <roapi.h>
#include <wrl.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.applicationmodel.core.h>
#include <windows.applicationmodel.h>
#include <windows.ui.core.h>
#include <windows.foundation.h>
#include <windows.devices.input.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Display.h>
#include <winrt/Windows.Graphics.Display.Core.h>
#include <winrt/Windows.Media.Capture.h>

#include "runtime_config.h"
#include "launcher_common.h"
#include "i18n.h"
#include "crash_report.h"
#include "mod_defaults.h"
#include "minecraft_auth.h"
#include "profiles.h"
#include "auth_screen.h"
#include "launcher_ui.h"
#include "dashboard_data.h"
#include "launcher_mouse.h"
#include "remote_file_server.h"
#include "app_globals.h"
#include "loader.h"
#include "runtime_manager.h"
#include "minecraft_launch.h"
#include "telemetry.h"
#include "update_check.h"

using i18n::Tr;
using i18n::TrFormat;

// ICoreWindowInterop is forward-declared without a GUID, so IID_PPV_ARGS
// cannot use it directly. Redeclare it with the correct uuid here.
MIDL_INTERFACE("45D64A29-A63B-4948-AE11-979AC0A4C806")
ICoreWindowInterop : public IUnknown
{
public:
    virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(HWND* hwnd) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_MessageHandled(unsigned char value) = 0;
};

using namespace Microsoft::WRL;
using namespace Microsoft::WRL::Wrappers;
using namespace ABI::Windows::ApplicationModel;
using namespace ABI::Windows::ApplicationModel::Core;
using namespace ABI::Windows::UI::Core;
using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Foundation::Collections;

static bool g_setWindowCalled = false;
static HRESULT g_windowInteropHr = E_NOTIMPL;
static HRESULT g_getWindowHandleHr = E_NOTIMPL;
static HWND g_windowHandle = NULL;
ComPtr<ICoreWindow> g_authWindow;
using CoreWindowClosedHandler = ABI::Windows::Foundation::__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CCoreWindowEventArgs_t;
using CoreWindowVisibilityHandler = ABI::Windows::Foundation::__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CVisibilityChangedEventArgs_t;
using CoreWindowActivatedHandler = ABI::Windows::Foundation::__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CWindowActivatedEventArgs_t;
static ComPtr<CoreWindowClosedHandler> g_coreWindowClosedHandler;
static ComPtr<CoreWindowVisibilityHandler> g_coreWindowVisibilityHandler;
static ComPtr<CoreWindowActivatedHandler> g_coreWindowActivatedHandler;
static EventRegistrationToken g_coreWindowClosedToken = {};
static EventRegistrationToken g_coreWindowVisibilityToken = {};
static EventRegistrationToken g_coreWindowActivatedToken = {};
static bool g_coreWindowLifecycleHooksInstalled = false;
static std::atomic<bool> g_coreWindowVisibleForInput{ true };
static std::atomic<bool> g_coreWindowActivatedForInput{ true };
static std::atomic<unsigned long long> g_coreWindowInputStateChangedMs{ 0 };

static void LogLifecycleEvent(const wchar_t* reason) {
    WriteLogF(L"%s minecraftRunning=%d",
        reason ? reason : L"Lifecycle event",
        g_minecraftRunning.load() ? 1 : 0);
}

static void MarkCoreWindowInputStateChanged() {
    g_coreWindowInputStateChangedMs.store(static_cast<unsigned long long>(GetTickCount64()));
}

bool CoreWindowAcceptsInput() {
    if (!g_coreWindowVisibleForInput.load() || !g_coreWindowActivatedForInput.load()) {
        return false;
    }
    const unsigned long long changed = g_coreWindowInputStateChangedMs.load();
    return changed == 0 || (static_cast<unsigned long long>(GetTickCount64()) - changed) >= 250ULL;
}

// stops an os suspend from being reported as a crash
static void MarkLaunchSuspendedIfRunning() {
    const std::wstring runtimeRoot = GetEnvVarString(L"MC_RUNTIME_DIR");
    if (runtimeRoot.empty()) return;
    if (GetFileAttributesW(CrashLaunchMarkerPath(runtimeRoot).c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (!WriteTextFile(LaunchSuspendedMarkerPath(runtimeRoot), L"suspended\n")) {
        WriteLog(L"Minecraft suspension marker could not be written");
    }
}

static void ClearLaunchSuspendedMarker() {
    const std::wstring runtimeRoot = GetEnvVarString(L"MC_RUNTIME_DIR");
    if (runtimeRoot.empty()) return;
    DeleteFileW(LaunchSuspendedMarkerPath(runtimeRoot).c_str());
}

static void RegisterLifecycleHandlers(ICoreApplication* coreApp) {
    if (!coreApp) return;

    EventRegistrationToken token = {};
    HRESULT hr = coreApp->add_Suspending(
        Callback<IEventHandler<SuspendingEventArgs*>>(
            [](IInspectable*, ISuspendingEventArgs*) -> HRESULT {
                LogLifecycleEvent(L"CoreApplication Suspending");
                bandit::playClock.Suspend(true);
                MarkLaunchSuspendedIfRunning();
                telemetry::QueueSuspend();
                return S_OK;
            }).Get(),
        &token);
    if (FAILED(hr)) {
        WriteLogF(L"CoreApplication add_Suspending failed hr=0x%08X", hr);
    }

    hr = coreApp->add_Resuming(
        Callback<IEventHandler<IInspectable*>>(
            [](IInspectable*, IInspectable*) -> HRESULT {
                WriteLog(L"CoreApplication Resuming");
                bandit::playClock.Suspend(false);
                ClearLaunchSuspendedMarker();
                return S_OK;
            }).Get(),
        &token);
    if (FAILED(hr)) {
        WriteLogF(L"CoreApplication add_Resuming failed hr=0x%08X", hr);
    }

    ComPtr<ICoreApplication2> coreApp2;
    hr = coreApp->QueryInterface(IID_PPV_ARGS(&coreApp2));
    if (FAILED(hr)) {
        WriteLogF(L"CoreApplication2 unavailable hr=0x%08X", hr);
        return;
    }

    hr = coreApp2->add_EnteredBackground(
        Callback<IEventHandler<EnteredBackgroundEventArgs*>>(
            [](IInspectable*, IEnteredBackgroundEventArgs*) -> HRESULT {
                LogLifecycleEvent(L"CoreApplication EnteredBackground");
                return S_OK;
            }).Get(),
        &token);
    if (FAILED(hr)) {
        WriteLogF(L"CoreApplication add_EnteredBackground failed hr=0x%08X", hr);
    }

    hr = coreApp2->add_LeavingBackground(
        Callback<IEventHandler<LeavingBackgroundEventArgs*>>(
            [](IInspectable*, ILeavingBackgroundEventArgs*) -> HRESULT {
                WriteLog(L"CoreApplication LeavingBackground");
                return S_OK;
            }).Get(),
        &token);
    if (FAILED(hr)) {
        WriteLogF(L"CoreApplication add_LeavingBackground failed hr=0x%08X", hr);
    }
}

using CoreWindowPointerHandler = ABI::Windows::Foundation::__FITypedEventHandler_2_Windows__CUI__CCore__CCoreWindow_Windows__CUI__CCore__CPointerEventArgs_t;
static ComPtr<CoreWindowPointerHandler> g_pointerHandler;
static EventRegistrationToken g_pointerMovedToken{};
static EventRegistrationToken g_pointerPressedToken{};
static EventRegistrationToken g_pointerReleasedToken{};
static EventRegistrationToken g_pointerWheelToken{};
using MouseDeviceMovedHandler = ABI::Windows::Foundation::__FITypedEventHandler_2_Windows__CDevices__CInput__CMouseDevice_Windows__CDevices__CInput__CMouseEventArgs_t;
static ComPtr<ABI::Windows::Devices::Input::IMouseDevice> g_nativeMouseDevice;
static ComPtr<MouseDeviceMovedHandler> g_nativeMouseMovedHandler;
static EventRegistrationToken g_nativeMouseMovedToken{};

static winrt::Windows::Media::Capture::MediaCapture g_microphoneAccess{ nullptr };

static void RequestMicrophoneAccess() {
    try {
        winrt::Windows::Media::Capture::MediaCaptureInitializationSettings settings;
        settings.StreamingCaptureMode(winrt::Windows::Media::Capture::StreamingCaptureMode::Audio);
        g_microphoneAccess = winrt::Windows::Media::Capture::MediaCapture();
        auto request = g_microphoneAccess.InitializeAsync(settings);
        request.Completed([](winrt::Windows::Foundation::IAsyncAction const& action,
                             winrt::Windows::Foundation::AsyncStatus status) {
            if (status == winrt::Windows::Foundation::AsyncStatus::Completed) {
                WriteLog(L"Microphone access granted");
            } else {
                WriteLogF(L"Microphone access not granted status=%d hr=0x%08X",
                    static_cast<int>(status), static_cast<unsigned>(action.ErrorCode().value));
            }
            if (g_microphoneAccess) {
                g_microphoneAccess.Close();
                g_microphoneAccess = nullptr;
            }
        });
    } catch (winrt::hresult_error const& e) {
        WriteLogF(L"Microphone access request failed hr=0x%08X", static_cast<unsigned>(e.code().value));
    }
}

static void RegisterCoreWindowPointerHandlers(ICoreWindow* window) {
    if (!window) return;
    g_pointerHandler = Callback<CoreWindowPointerHandler>(
        [](ICoreWindow* sender, IPointerEventArgs* args) -> HRESULT {
            if (!sender || !args) return S_OK;
            ComPtr<ABI::Windows::UI::Input::IPointerPoint> point;
            if (FAILED(args->get_CurrentPoint(point.GetAddressOf())) || !point) return S_OK;
            ABI::Windows::Foundation::Point position{};
            ABI::Windows::Foundation::Rect bounds{};
            point->get_Position(&position);
            sender->get_Bounds(&bounds);
            LauncherMouseNativeMove(position.X, position.Y, bounds.Width, bounds.Height);

            ComPtr<ABI::Windows::UI::Input::IPointerPointProperties> props;
            if (SUCCEEDED(point->get_Properties(props.GetAddressOf())) && props) {
                boolean left = false;
                props->get_IsLeftButtonPressed(&left);
                LauncherMouseNativeLeftButton(left != 0);
                boolean right = false;
                props->get_IsRightButtonPressed(&right);
                LauncherMouseNativeRightButton(right != 0);
                INT32 wheel = 0;
                props->get_MouseWheelDelta(&wheel);
                if (wheel != 0) {
                    LauncherMouseNativeWheel(wheel);
                }
            }
            return S_OK;
        });
    HRESULT hr = window->add_PointerMoved(g_pointerHandler.Get(), &g_pointerMovedToken);
    if (FAILED(hr)) WriteLogF(L"CoreWindow add_PointerMoved failed hr=0x%08X", hr);
    hr = window->add_PointerPressed(g_pointerHandler.Get(), &g_pointerPressedToken);
    if (FAILED(hr)) WriteLogF(L"CoreWindow add_PointerPressed failed hr=0x%08X", hr);
    hr = window->add_PointerReleased(g_pointerHandler.Get(), &g_pointerReleasedToken);
    if (FAILED(hr)) WriteLogF(L"CoreWindow add_PointerReleased failed hr=0x%08X", hr);
    hr = window->add_PointerWheelChanged(g_pointerHandler.Get(), &g_pointerWheelToken);
    if (FAILED(hr)) WriteLogF(L"CoreWindow add_PointerWheelChanged failed hr=0x%08X", hr);
    hr = window->put_PointerCursor(nullptr);
    if (FAILED(hr)) WriteLogF(L"CoreWindow put_PointerCursor(null) failed hr=0x%08X", hr);

    ComPtr<ABI::Windows::Devices::Input::IMouseDeviceStatics> mouseStatics;
    hr = GetActivationFactory(
        HStringReference(RuntimeClass_Windows_Devices_Input_MouseDevice).Get(),
        mouseStatics.GetAddressOf());
    if (SUCCEEDED(hr) && mouseStatics) {
        hr = mouseStatics->GetForCurrentView(g_nativeMouseDevice.GetAddressOf());
        if (SUCCEEDED(hr) && g_nativeMouseDevice) {
            g_nativeMouseMovedHandler = Callback<MouseDeviceMovedHandler>(
                [](ABI::Windows::Devices::Input::IMouseDevice*,
                   ABI::Windows::Devices::Input::IMouseEventArgs* args) -> HRESULT {
                    if (!args || !g_authWindow) return S_OK;
                    ABI::Windows::Devices::Input::MouseDelta delta{};
                    ABI::Windows::Foundation::Rect bounds{};
                    if (SUCCEEDED(args->get_MouseDelta(&delta)) &&
                        SUCCEEDED(g_authWindow->get_Bounds(&bounds))) {
                        LauncherMouseNativeDelta(delta.X, delta.Y, bounds.Width, bounds.Height);
                    }
                    return S_OK;
                });
            hr = g_nativeMouseDevice->add_MouseMoved(g_nativeMouseMovedHandler.Get(), &g_nativeMouseMovedToken);
        }
    }
    if (FAILED(hr)) WriteLogF(L"Native mouse moved handler unavailable hr=0x%08X", hr);
    WriteLog(L"CoreWindow pointer handlers installed");
}

static void RegisterCoreWindowLifecycleHandlers(ICoreWindow* window) {
    if (!window || g_coreWindowLifecycleHooksInstalled) return;

    g_coreWindowClosedHandler = Callback<CoreWindowClosedHandler>(
        [](ICoreWindow*, ICoreWindowEventArgs*) -> HRESULT {
            LogLifecycleEvent(L"CoreWindow Closed");
            return S_OK;
        });

    HRESULT hr = window->add_Closed(g_coreWindowClosedHandler.Get(), &g_coreWindowClosedToken);
    if (FAILED(hr)) {
        WriteLogF(L"CoreWindow add_Closed failed hr=0x%08X", hr);
    }

    g_coreWindowVisibilityHandler = Callback<CoreWindowVisibilityHandler>(
        [](ICoreWindow*, IVisibilityChangedEventArgs* args) -> HRESULT {
            boolean visible = true;
            if (args) {
                args->get_Visible(&visible);
            }
            const bool oldVisible = g_coreWindowVisibleForInput.exchange(visible ? true : false);
            if (oldVisible != (visible ? true : false)) {
                MarkCoreWindowInputStateChanged();
            }
            WriteLogF(L"CoreWindow VisibilityChanged visible=%d minecraftRunning=%d",
                visible ? 1 : 0,
                g_minecraftRunning.load() ? 1 : 0);
            return S_OK;
        });

    hr = window->add_VisibilityChanged(g_coreWindowVisibilityHandler.Get(), &g_coreWindowVisibilityToken);
    if (FAILED(hr)) {
        WriteLogF(L"CoreWindow add_VisibilityChanged failed hr=0x%08X", hr);
    }

    g_coreWindowActivatedHandler = Callback<CoreWindowActivatedHandler>(
        [](ICoreWindow*, IWindowActivatedEventArgs* args) -> HRESULT {
            CoreWindowActivationState state = CoreWindowActivationState_CodeActivated;
            if (args) {
                args->get_WindowActivationState(&state);
            }
            const bool active = state != CoreWindowActivationState_Deactivated;
            const bool oldActive = g_coreWindowActivatedForInput.exchange(active);
            if (oldActive != active) {
                MarkCoreWindowInputStateChanged();
            }
            WriteLogF(L"CoreWindow Activated state=%d active=%d minecraftRunning=%d",
                static_cast<int>(state),
                active ? 1 : 0,
                g_minecraftRunning.load() ? 1 : 0);
            return S_OK;
        });

    hr = window->add_Activated(g_coreWindowActivatedHandler.Get(), &g_coreWindowActivatedToken);
    if (FAILED(hr)) {
        WriteLogF(L"CoreWindow add_Activated failed hr=0x%08X", hr);
    }

    RegisterCoreWindowPointerHandlers(window);

    g_coreWindowLifecycleHooksInstalled = true;
    WriteLog(L"CoreWindow lifecycle handlers installed");
}
static bool WriteHwndFile(const std::wstring& dir, HWND hwnd) {
    if (dir.empty() || !hwnd) return false;

    EnsureDirectoryTree(dir);

    wchar_t hpath[MAX_PATH];
    swprintf_s(hpath, L"%s\\hwnd.txt", dir.c_str());
    FILE* hf = nullptr;
    _wfopen_s(&hf, hpath, L"w");
    if (!hf) return false;

    fprintf(hf, "%llu", (unsigned long long)(uintptr_t)hwnd);
    fclose(hf);
    return true;
}

static void LogPlatformBudget() {
    unsigned long long limitMb = 0;
    unsigned long long usedMb = 0;
    if (ReadAppMemoryBudget(limitMb, usedMb)) {
        WriteLogF(L"app memory budget: %llu MB limit, %llu MB in use", limitMb, usedMb);
    } else {
        WriteLog(L"app memory budget: unavailable");
    }

    SYSTEM_INFO info = {};
    GetNativeSystemInfo(&info);
    // GetActiveProcessorCount is desktop partition only and this builds as WINAPI_FAMILY_APP
    DWORD_PTR mask = info.dwActiveProcessorMask;
    int active = 0;
    while (mask) {
        active += (int)(mask & 1);
        mask >>= 1;
    }
    WriteLogF(L"processors: %u reported, %d in active mask", info.dwNumberOfProcessors, active);
}

static void ApplyMesaEnvOverrides(const std::wstring& exeDir) {
    const std::wstring path = exeDir + L"\\mesa_env.txt";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const std::wstring tpl =
            L"# Mesa environment overrides, applied before the GLFW shim loads Mesa.\n"
            L"# One NAME=VALUE per line. Lines starting with # are ignored.\n"
            L"#\n"
            L"# These are set after the launcher's own, so anything here wins. Already set:\n"
            L"#   mesa_glthread=true\n"
            L"#   MESA_SHADER_CACHE_DIR, MESA_SHADER_CACHE_MAX_SIZE=1G\n"
            L"#\n"
            L"# Check mc_launch.log for \"mesa_env.txt applying:\" to confirm what was picked up.\n"
            L"\n"
            L"# Overlay live GPU stats. Two rows, one graph per row, comma separates columns.\n"
            L"# Start here, then add counters once you know what you are looking for.\n"
            L"#GALLIUM_HUD=fps,frametime;draw-calls,num-bytes-uploaded\n"
            L"\n"
            L"# Bigger text if 1080p on a TV makes the default unreadable.\n"
            L"#GALLIUM_HUD_SCALE=2\n"
            L"\n"
            L"# Log every shader cache miss. Use this to prove the disk cache is working,\n"
            L"# a miss on every new chunk would explain stutter that is not GC.\n"
            L"#MESA_SHADER_CACHE_DISABLE=false\n"
            L"#MESA_GLSL_CACHE_DISABLE=false\n"
            L"\n"
            L"# Turn glthread off to see whether it is helping or hurting on this hardware.\n"
            L"#mesa_glthread=false\n";
        if (WriteTextFile(path, tpl)) {
            WriteLogF(L"mesa_env.txt seeded at %s", path.c_str());
        }
    }

    std::wstring text;
    if (!ReadTextFile(path, text)) {
        WriteLogF(L"mesa_env.txt not present at %s, using built in mesa settings only", path.c_str());
        return;
    }

    int applied = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring line = TrimWhitespace(text.substr(pos, end - pos));
        pos = end + 1;

        if (line.empty() || line[0] == L'#') continue;
        const size_t eq = line.find(L'=');
        if (eq == std::wstring::npos || eq == 0) {
            WriteLogF(L"mesa_env.txt ignoring line, not NAME=VALUE: %s", line.c_str());
            continue;
        }
        const std::wstring name = TrimWhitespace(line.substr(0, eq));
        const std::wstring value = TrimWhitespace(line.substr(eq + 1));
        SetEnvironmentVariableW(name.c_str(), value.c_str());
        WriteLogF(L"mesa_env.txt applying: %s=%s", name.c_str(), value.c_str());
        ++applied;
    }
    WriteLogF(L"mesa_env.txt applied %d override(s) from %s", applied, path.c_str());
}

static double HdmiPixelsPerViewPixel(ICoreWindow* window) {
    if (!window) return 0.0;
    ABI::Windows::Foundation::Rect bounds = {};
    if (FAILED(window->get_Bounds(&bounds)) || bounds.Height <= 0.0f) return 0.0;
    try {
        auto hdmi = winrt::Windows::Graphics::Display::Core::HdmiDisplayInformation::GetForCurrentView();
        if (!hdmi) return 0.0;
        auto mode = hdmi.GetCurrentDisplayMode();
        if (!mode) return 0.0;
        const uint32_t rawHeight = mode.ResolutionHeightInRawPixels();
        WriteLogF(L"display scale: hdmi mode %ux%u, window %.0fx%.0f",
            mode.ResolutionWidthInRawPixels(), rawHeight, bounds.Width, bounds.Height);
        return rawHeight > 0 ? rawHeight / (double)bounds.Height : 0.0;
    } catch (const winrt::hresult_error& ex) {
        WriteLogF(L"display scale: hdmi display mode unavailable hr=0x%08X",
            static_cast<unsigned int>(ex.code()));
        return 0.0;
    }
}

static void DetectDisplayScale(ICoreWindow* window) {
    try {
        // the console reports 1.0 here whatever the tv mode is, the hdmi mode gives the real ratio
        double rawPixelsPerViewPixel = HdmiPixelsPerViewPixel(window);
        if (rawPixelsPerViewPixel <= 0.0) {
            rawPixelsPerViewPixel =
                winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView()
                    .RawPixelsPerViewPixel();
        }
        if (rawPixelsPerViewPixel >= 0.25 && rawPixelsPerViewPixel <= 8.0) {
            wchar_t scaleText[32] = {};
            swprintf_s(scaleText, L"%.6f", rawPixelsPerViewPixel);
            SetEnvironmentVariableW(L"MC_RAW_PIXELS_PER_VIEW_PIXEL", scaleText);
            WriteLogF(L"display scale: rawPixelsPerViewPixel=%s", scaleText);
        }
    } catch (const winrt::hresult_error& ex) {
        WriteLogF(L"display scale: DisplayInformation unavailable hr=0x%08X msg=%s",
            static_cast<unsigned int>(ex.code()), ex.message().c_str());
    }
}

void ShowUnsupportedConsole() {
    AuthScreenRenderer rendererInstance;
    AuthScreenRenderer* renderer = rendererInstance.Initialize(g_authWindow.Get()) ? &rendererInstance : nullptr;
    AuthUiState state;
    state.showDeviceCode = false;
    state.title = L"Bandit Launcher";
    state.status = Tr(L"Xbox One is not supported");
    state.detail = Tr(L"Bandit Launcher needs an Xbox Series X or Xbox Series S.");
    state.progress = 1.0f;
    state.isError = true;
    for (;;) SleepWithAuthUi(renderer, state, 1000);
}

class App : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>, IFrameworkView>
{
public:
    HRESULT STDMETHODCALLTYPE Initialize(ICoreApplicationView*) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE SetWindow(ICoreWindow* window) override {
        g_setWindowCalled = true;
        g_authWindow = window;
        if (g_logDir.empty()) {
            std::wstring localDir = GetLocalStateDir();
            if (localDir.empty()) localDir = GetExecutableDir();
            g_logDir = LogsCurrentDir(localDir);
        }
        EnsureDirectoryTree(g_logDir);
        SetEnvironmentVariableW(L"MC_LOG_DIR", g_logDir.c_str());

        // On Xbox, the B button is also treated as a UWP Back request. If it is
        // not handled here, the shell can suspend/back out of the app before the
        // game sees the controller input.
        ComPtr<ISystemNavigationManagerStatics> navStatics;
        HRESULT navHr = GetActivationFactory(
            HStringReference(RuntimeClass_Windows_UI_Core_SystemNavigationManager).Get(),
            navStatics.GetAddressOf());
        if (SUCCEEDED(navHr)) {
            ComPtr<ISystemNavigationManager> navManager;
            navHr = navStatics->GetForCurrentView(navManager.GetAddressOf());
            if (SUCCEEDED(navHr)) {
                EventRegistrationToken token = {};
                navHr = navManager->add_BackRequested(
                    Callback<IEventHandler<BackRequestedEventArgs*>>(
                        [](IInspectable*, IBackRequestedEventArgs* args) -> HRESULT {
                            if (args) {
                                args->put_Handled(TRUE);
                            }
                            WriteLogF(L"SetWindow: BackRequested handled minecraftRunning=%d",
                                g_minecraftRunning.load() ? 1 : 0);
                            return S_OK;
                        }).Get(),
                    &token);
                if (SUCCEEDED(navHr)) {
                    WriteLog(L"SetWindow: BackRequested handler installed");
                } else {
                    WriteLogF(L"SetWindow: add_BackRequested failed hr=0x%08X", navHr);
                }
            } else {
                WriteLogF(L"SetWindow: GetForCurrentView failed hr=0x%08X", navHr);
            }
        } else {
            WriteLogF(L"SetWindow: SystemNavigationManager activation failed hr=0x%08X", navHr);
        }

        ComPtr<ICoreWindowInterop> interop;
        g_windowInteropHr = window->QueryInterface(IID_PPV_ARGS(&interop));
        if (SUCCEEDED(g_windowInteropHr)) {
            g_windowHandle = NULL;
            g_getWindowHandleHr = interop->get_WindowHandle(&g_windowHandle);
            if (FAILED(g_getWindowHandleHr)) {
                WriteLogF(L"SetWindow: get_WindowHandle failed hr=0x%08X", g_getWindowHandleHr);
            } else if (g_windowHandle) {
                if (WriteHwndFile(g_logDir, g_windowHandle)) {
                    WriteLogF(L"SetWindow: HWND=0x%p written to hwnd.txt", g_windowHandle);
                } else {
                    WriteLogF(L"SetWindow: failed to open hwnd.txt err=%u", GetLastError());
                }
            } else {
                WriteLog(L"SetWindow: get_WindowHandle returned null HWND");
            }
        } else {
            WriteLogF(L"SetWindow: failed to query ICoreWindowInterop hr=0x%08X", g_windowInteropHr);
        }
        RegisterCoreWindowLifecycleHandlers(window);
        PublishCoreWindowProperty(window);
        HRESULT activateHr = window->Activate();
        if (FAILED(activateHr)) {
            WriteLogF(L"SetWindow: CoreWindow.Activate failed hr=0x%08X", activateHr);
        }
        RequestMicrophoneAccess();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Load(HSTRING) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE Run() override
    {
        const std::wstring packageDir = GetExecutableDir();
        std::wstring exeDir = GetLocalStateDir();
        if (exeDir.empty()) {
            exeDir = packageDir;
        }

        g_logDir = LogsCurrentDir(exeDir);
        EnsureDirectoryTree(g_logDir);
        ArchiveCurrentLogsToPrevious(exeDir);
        EnsureDirectoryTree(g_logDir);

        // has to run before anything logs
        {
            wchar_t lp[MAX_PATH];
            swprintf_s(lp, L"%s\\mc_launch.log", g_logDir.c_str());
            // capture the crash sources before the archive removes them
            telemetry::PrepareHardCrash(exeDir);
            ArchivePreviousCrashIfNeeded(exeDir);
            FILE* clf = nullptr;
            _wfopen_s(&clf, lp, L"w");
            if (clf) fclose(clf);
        }

        SetCurrentDirectoryW(exeDir.c_str());
        SetEnvironmentVariableW(L"MC_RUNTIME_DIR", exeDir.c_str());
        SetEnvironmentVariableW(L"MC_LOG_DIR", g_logDir.c_str());
        i18n::Init();
        if (!IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) {
            WriteLog(L"No AVX2, this is an Xbox One. Showing the unsupported console screen");
            ShowUnsupportedConsole();
            return S_OK;
        }
        ApplyMouseSensitivity(LoadMouseSensitivity());
        telemetry::ReportHardCrash(exeDir);
        telemetry::FlushQueueAsync();
        updates::StartCheckAsync();
        const std::wstring graphicsRuntime = DetectGraphicsRuntimeName();
        SetEnvironmentVariableW(L"MC_GRAPHICS_RUNTIME", graphicsRuntime.c_str());
        SetEnvironmentVariableW(L"mesa_glthread", L"true");
        const std::wstring mesaCacheDir = exeDir + L"\\mesa_cache";
        if (EnsureDirectoryTree(mesaCacheDir)) {
            // UWP has no XDG_CACHE_HOME or HOME so mesa disables its shader disk cache unless the dir is set explicitly
            SetEnvironmentVariableW(L"MESA_SHADER_CACHE_DIR", mesaCacheDir.c_str());
            SetEnvironmentVariableW(L"MESA_SHADER_CACHE_MAX_SIZE", L"1G");
            WriteLogF(L"mesa shader cache dir=%s", mesaCacheDir.c_str());
        }
        WriteLog(L"mesa_glthread enabled");
        // here and not in SetWindow, Run starts the log afresh
        DetectDisplayScale(g_authWindow.Get());
        ApplyMesaEnvOverrides(exeDir);

        WriteLog(L"=== MC.App Run() started ===");
        WriteLogF(L"graphicsRuntime=%s", graphicsRuntime.c_str());
        LogPlatformBudget();
        WriteLogF(L"SetWindow called=%d", g_setWindowCalled ? 1 : 0);
        WriteLogF(L"SetWindow QueryInterface hr=0x%08X", g_windowInteropHr);
        WriteLogF(L"SetWindow get_WindowHandle hr=0x%08X", g_getWindowHandleHr);
        WriteLogF(L"Stored HWND=0x%p", g_windowHandle);
        wchar_t cwd[MAX_PATH] = {};
        GetCurrentDirectoryW(MAX_PATH, cwd);
        WriteLogF(L"cwd=%s", cwd);
        if (g_windowHandle) {
            if (WriteHwndFile(g_logDir, g_windowHandle)) {
                WriteLog(L"Run: rewrote hwnd.txt from stored HWND");
            } else {
                WriteLogF(L"Run: failed to rewrite hwnd.txt err=%u", GetLastError());
            }
        }

        LaunchAuthConfig authConfig;
        bool authConfigReady = false;
        for (;;) {
        bool repairDownloads = false;
        while (true) {
            if (!authConfigReady && !ResolveLaunchAuthConfig(g_authWindow.Get(), authConfig)) {
                WriteLog(L"Dynamic authentication failed");
                Sleep(1000);
                continue;
            }
            authConfigReady = true;

            const MainMenuAction menuAction = ShowMainMenu(g_authWindow.Get(), authConfig, exeDir);
            if (menuAction == MainMenuAction::Play) {
                if (RemoteFileImportRunning()) continue;
                break;
            }
            if (menuAction == MainMenuAction::RepairDownloads) {
                repairDownloads = true;
                break;
            }

            ClearRefreshToken();
            authConfig = LaunchAuthConfig{};
            authConfigReady = false;
            WriteLog(L"Saved Microsoft refresh token cleared by sign out");
        }

        EnsureProfilesInitialized(exeDir);
        const Profile selectedProfile = GetProfileById(exeDir, GetActiveProfileId(exeDir));
        const LaunchTarget selectedTarget = ResolveProfileTarget(exeDir, selectedProfile);
        WriteLogF(L"Selected profile id=%s name=%s target=%s minecraft=%s loader=%s loaderVersion=%s",
            selectedProfile.id.c_str(),
            selectedProfile.name.c_str(),
            selectedTarget.targetId.c_str(),
            selectedTarget.minecraftVersion.c_str(),
            selectedTarget.loader.c_str(),
            selectedTarget.loaderVersion.c_str());
        const MinecraftVersionInfo selectedInfo = ResolveVersionInfo(packageDir, exeDir, selectedTarget);
        if (!selectedInfo.supported) {
            WriteLogF(L"Unsupported launch target: %s manifest=%s assetIndex=%s launchVersion=%s mainClass=%s loaderJar=%s bundledMods=%s",
                selectedTarget.targetId.c_str(),
                selectedInfo.manifestPath.empty() ? L"(none)" : selectedInfo.manifestPath.c_str(),
                selectedInfo.assetIndex.empty() ? L"(none)" : selectedInfo.assetIndex.c_str(),
                selectedInfo.launchVersion.empty() ? L"(none)" : selectedInfo.launchVersion.c_str(),
                selectedInfo.mainClass.empty() ? L"(none)" : selectedInfo.mainClass.c_str(),
                selectedInfo.loaderJar.empty() ? L"(none)" : selectedInfo.loaderJar.c_str(),
                selectedInfo.bundledModsDir.empty() ? L"(none)" : selectedInfo.bundledModsDir.c_str());
            const std::wstring targetName = TargetProfileText(selectedTarget);
            std::wstring unsupportedDetail;
            if (selectedInfo.manifestPath.empty()) {
                unsupportedDetail = TrFormat(L"{0} is in the catalog, but its download manifest is missing from the installed package. Rebuild/reinstall the launcher with per-version manifests enabled.", { targetName });
            } else if (selectedInfo.assetIndex.empty() || selectedInfo.launchVersion.empty() || selectedInfo.mainClass.empty()) {
                unsupportedDetail = TrFormat(L"{0} is in the catalog, but its download manifest is incomplete. Reinstall the latest launcher build.", { targetName });
            } else if (!selectedInfo.missingBundledModsDir.empty()) {
                unsupportedDetail = TrFormat(L"{0} is in the catalog, but its bundled mods are missing from the installed package. Expected {1}. Rebuild without -SkipVersionCompat and reinstall.",
                    { targetName, selectedInfo.missingBundledModsDir });
            } else {
                unsupportedDetail = TrFormat(L"{0} is in the catalog, but its launch provider is not available in this build yet.", { targetName });
            }
            AuthScreenRenderer unsupportedRendererInstance;
            AuthScreenRenderer* unsupportedRenderer = nullptr;
            if (unsupportedRendererInstance.Initialize(g_authWindow.Get())) {
                unsupportedRenderer = &unsupportedRendererInstance;
            }
            AuthUiState unsupportedState;
            RenderPreparationProgress(
                unsupportedRenderer,
                unsupportedState,
                Tr(L"Unsupported launch target"),
                unsupportedDetail.c_str(),
                1.0f);
            SleepWithAuthUi(unsupportedRenderer, unsupportedState, 8000);
            continue;
        }

        if (exeDir != packageDir && !IsLocalRuntimeSeedCurrent(packageDir, exeDir)) {
            AuthScreenRenderer prepRendererInstance;
            AuthScreenRenderer* prepRenderer = nullptr;
            if (prepRendererInstance.Initialize(g_authWindow.Get())) {
                prepRenderer = &prepRendererInstance;
            }

            AuthUiState prepState;
            RenderPreparationProgress(
                prepRenderer,
                prepState,
                Tr(L"Preparing local runtime"),
                Tr(L"Copying packaged files into writable app storage"),
                0.04f);

            const bool seeded = SeedLocalRuntime(packageDir, exeDir,
                [&](const wchar_t* status, const wchar_t* detail, float progress) {
                    RenderPreparationProgress(prepRenderer, prepState, status, detail, progress);
                });

            if (!seeded) {
                RenderPreparationProgress(prepRenderer, prepState, Tr(L"Runtime copy failed"), Tr(L"Check available storage and retry from the menu"), 1.0f);
                SleepWithAuthUi(prepRenderer, prepState, 5000);
                continue;
            }
            SleepWithAuthUi(prepRenderer, prepState, 350);
        } else if (exeDir != packageDir) {
            WriteLog(L"LocalState runtime seed is current; skipping copy");
        }

        EnsureProfilesInitialized(exeDir);
        const LaunchTarget launchTarget = ResolveProfileTarget(exeDir, GetProfileById(exeDir, GetActiveProfileId(exeDir)));
        const MinecraftVersionInfo versionInfo = ResolveVersionInfo(packageDir, exeDir, launchTarget);
        WriteLogF(L"Launch target=%s manifest=%s assetIndex=%s launchVersion=%s mainClass=%s loaderJar=%s bundledMods=%s supported=%d",
            versionInfo.targetId.c_str(),
            versionInfo.manifestPath.empty() ? L"(none)" : versionInfo.manifestPath.c_str(),
            versionInfo.assetIndex.empty() ? L"(none)" : versionInfo.assetIndex.c_str(),
            versionInfo.launchVersion.empty() ? L"(none)" : versionInfo.launchVersion.c_str(),
            versionInfo.mainClass.empty() ? L"(none)" : versionInfo.mainClass.c_str(),
            versionInfo.loaderJar.empty() ? L"(none)" : versionInfo.loaderJar.c_str(),
            versionInfo.bundledModsDir.empty() ? L"(none)" : versionInfo.bundledModsDir.c_str(),
            versionInfo.supported ? 1 : 0);

        {
            AuthScreenRenderer downloadRendererInstance;
            AuthScreenRenderer* downloadRenderer = nullptr;
            if (downloadRendererInstance.Initialize(g_authWindow.Get())) {
                downloadRenderer = &downloadRendererInstance;
            }

            AuthUiState downloadState;
            auto& transfer = downloadState.hub;
            bandit::LoadOptions(transfer, exeDir);
            const std::wstring manifestPath = versionInfo.manifestPath.empty()
                ? (packageDir + L"\\download_manifest.tsv")
                : versionInfo.manifestPath;
            RenderPreparationProgress(
                downloadRenderer,
                downloadState,
                Tr(L"Checking installed files"),
                Tr(L"Validating Minecraft downloads"),
                0.0f);

            int downloadAttempt = 0;
            bool downloadCancelled = false;
            std::wstring lastDownloadStatus, lastDownloadDetail;
            for (;;) {
                ++downloadAttempt;
                DownloadOptions downloadOptions;
                downloadOptions.forceRepair = repairDownloads && downloadAttempt == 1;
                downloadOptions.workerCount = transfer.workers;
                transfer.paused = false;
                transfer.samples.clear();
                transfer.speed = 0;
                bool wasDown = true;
                ULONGLONG sampled = 0, previous = 0, transferred = 0;
                downloadOptions.transfer = [&](ULONGLONG received, ULONGLONG remaining, unsigned pending, const std::wstring& nextFile) {
                    transfer.nextFile = nextFile.empty() ? L"" : TrFormat(L"Next   /   {0}", {nextFile});
                    transferred = received;
                    if (!downloadRenderer) return false;
                    using namespace ABI::Windows::System;
                    bool down = AnyVirtualKeyDown(g_authWindow.Get(), {VirtualKey_GamepadA, VirtualKey_Space, VirtualKey_Enter});
                    auto& mouse = LauncherMouseInstance();
                    bool click = mouse.Visible() && mouse.TakeClick() && downloadRenderer->HitTest(mouse.X(), mouse.Y()) == 9000;
                    if ((down && !wasDown) || click) transfer.paused = !transfer.paused;
                    wasDown = down;
                    transfer.page = bandit::Transfer;
                    transfer.pending = pending;
                    transfer.remaining = remaining;
                    auto now = GetTickCount64();
                    if (!sampled) sampled = now;
                    if (now - sampled >= 500) {
                        transfer.speed = (received - previous) * 1000 / (now - sampled);
                        previous = received;
                        sampled = now;
                        if (transfer.samples.size() == 48) transfer.samples.erase(transfer.samples.begin());
                        transfer.samples.push_back(transfer.speed);
                    }
                    return transfer.paused;
                };

                if (EnsureRuntimeDownloads(
                    manifestPath,
                    exeDir,
                    versionInfo.targetId,
                    [&](const wchar_t* status, const wchar_t* detail, float progress) {
                        lastDownloadStatus = status ? status : L"";
                        lastDownloadDetail = detail ? detail : L"";
                        RenderPreparationProgress(downloadRenderer, downloadState, status, detail, progress);
                    },
                    downloadOptions)) {
                    transfer.page = bandit::Home;
                    if (transferred) bandit::RecordTransfer(transfer, exeDir, versionInfo.minecraftVersion, transferred);
                    RenderPreparationProgress(downloadRenderer, downloadState, Tr(L"Download complete"), Tr(L"Launching Minecraft"), 1.f);
                    break;
                }

                transfer.page = bandit::Home;
                WriteLogF(L"Runtime download/bootstrap failed attempt=%d; retrying", downloadAttempt);
                RenderPreparationProgress(
                    downloadRenderer,
                    downloadState,
                    lastDownloadStatus.empty() ? Tr(L"Download failed") : lastDownloadStatus.c_str(),
                    (TrFormat(L"{0}\nRetrying in 10 seconds. B or Escape returns to the menu", { lastDownloadDetail })).c_str(),
                    1.0f);
                for (int wait = 0; wait < 100 && !downloadCancelled; ++wait) {
                    SleepWithAuthUi(downloadRenderer, downloadState, 100);
                    downloadCancelled = AnyVirtualKeyDown(g_authWindow.Get(), {
                        ABI::Windows::System::VirtualKey_Escape,
                        ABI::Windows::System::VirtualKey_GamepadB });
                }
                if (downloadCancelled) break;
                RenderPreparationProgress(
                    downloadRenderer,
                    downloadState,
                    Tr(L"Retrying download"),
                    Tr(L"Checking Minecraft files again"),
                    0.0f);
            }

            if (downloadCancelled) continue;
            SleepWithAuthUi(downloadRenderer, downloadState, 250);
        }

        const JavaRuntimeInfo javaRuntime = ResolveJavaRuntimeInfo(packageDir, exeDir, versionInfo.javaRuntime);
        const std::wstring jreDir = javaRuntime.selectedDir;
        EnsureProfilesInitialized(exeDir);
        const std::wstring activeProfile = GetActiveProfileId(exeDir);
        const Profile activeProfileInfo = GetProfileById(exeDir, activeProfile);
        EnsureProfileGameDataInitialized(exeDir, activeProfile);
        const std::wstring sharedGameDir = exeDir + L"\\game";
        const std::wstring gameDir = ProfileGameDir(exeDir, activeProfile);
        const std::wstring javaExe = jreDir + L"\\bin\\java.exe";
        const std::wstring assetsDir = exeDir + L"\\assets";
        const std::wstring localNativesDir = exeDir + L"\\natives";
        const std::wstring packageNativesDir = packageDir + L"\\natives";
        const std::wstring effManifestPath = versionInfo.manifestPath.empty()
            ? (packageDir + L"\\download_manifest.tsv")
            : versionInfo.manifestPath;
        std::wstring targetNativesDir;
        std::wstring nativesDir;
        if (PrepareTargetNativeDir(effManifestPath, exeDir, packageDir, versionInfo.targetId, targetNativesDir)) {
            nativesDir = targetNativesDir;
        } else {
            nativesDir =
                GetFileAttributesW((packageNativesDir + L"\\lwjgl.dll").c_str()) != INVALID_FILE_ATTRIBUTES &&
                GetFileAttributesW((packageNativesDir + L"\\glfw.dll").c_str()) != INVALID_FILE_ATTRIBUTES
                    ? packageNativesDir
                    : localNativesDir;
            WriteLogF(L"Falling back to default natives for target=%s", versionInfo.targetId.c_str());
        }
        const std::wstring minecraftVersion = versionInfo.minecraftVersion;
        const std::wstring packageRuntimeDir = packageDir + L"\\runtime";
        const std::wstring packagedLibrariesDir = packageRuntimeDir + L"\\libraries";
        const std::wstring userModsDir = ProfileModsDir(exeDir, activeProfile);
        const std::wstring bundledModsDir = PrepareEffectiveBundledModsDir(
            exeDir,
            versionInfo.targetId,
            versionInfo.bundledModsDir,
            activeProfileInfo.controllerModEnabled);
        const std::wstring clientJar = sharedGameDir + L"\\versions\\" + minecraftVersion + L"\\" + minecraftVersion + L".jar";
        const std::wstring argsPath = g_logDir + L"\\java_args.txt";
        const std::wstring javaLog = g_logDir + L"\\java_output.log";

        WriteLogF(L"exeDir: %s", exeDir.c_str());
        WriteLogF(L"target java runtime: requested=%s resolved=%s packageRelative=%s javaBasePatch=%s zipfsPatch=%s",
            versionInfo.javaRuntime.c_str(),
            javaRuntime.runtimeId.c_str(),
            javaRuntime.packageRelativeDir.c_str(),
            javaRuntime.javaBasePatchName.c_str(),
            javaRuntime.zipfsPatchName.c_str());
        WriteLogF(L"jreDir: %s", jreDir.c_str());
        WriteLogF(L"jre release stamp: %s", FileStamp(jreDir + L"\\release").c_str());
        WriteLogF(L"local target jre release stamp: %s", FileStamp(javaRuntime.localDir + L"\\release").c_str());
        WriteLogF(L"package target jre release stamp: %s", FileStamp(javaRuntime.packageDir + L"\\release").c_str());
        WriteLogF(L"nativesDir: %s", nativesDir.c_str());
        WriteLogF(L"packagedLibrariesDir: %s", packagedLibrariesDir.c_str());
        WriteLogF(L"sharedGameDir: %s", sharedGameDir.c_str());
        WriteLogF(L"profileGameDir: %s", gameDir.c_str());
        WriteLogF(L"downloadedLibrariesDir: %s", (sharedGameDir + L"\\libraries").c_str());
        WriteLogF(L"profile controller mod enabled=%d", activeProfileInfo.controllerModEnabled ? 1 : 0);
        WriteLogF(L"bundledModsDir: %s", bundledModsDir.c_str());
        WriteLogF(L"userModsDir: %s", userModsDir.c_str());
        if (!activeProfileInfo.controllerModEnabled) {
            const int controllerRemoved = DeleteBanditControllerModsFromDir(userModsDir);
            if (controllerRemoved > 0) {
                WriteLogF(L"Removed %d Bandit controller mod(s) from active profile before launch", controllerRemoved);
            }
        } else {
            const int controlifyRemoved = DeleteControlifyModsFromDir(userModsDir);
            if (controlifyRemoved > 0) {
                WriteLogF(L"Removed %d Controlify mod(s) from active profile before launch", controlifyRemoved);
            }
        }
        const int blockedRemoved = PurgeBlockedModsFromDir(exeDir, userModsDir);
        if (blockedRemoved > 0) {
            WriteLogF(L"Removed %d blocked mod(s) from active profile before launch", blockedRemoved);
        }
        WriteLogF(L"java.exe  exists=%d", GetFileAttributesW(javaExe.c_str()) != INVALID_FILE_ATTRIBUTES);
        WriteLogF(L"gameDir   exists=%d", GetFileAttributesW(gameDir.c_str()) != INVALID_FILE_ATTRIBUTES);
        WriteLogF(L"clientJar exists=%d", GetFileAttributesW(clientJar.c_str()) != INVALID_FILE_ATTRIBUTES);
        LoaderPreLaunchContext preLaunchCtx;
        preLaunchCtx.exeDir = exeDir;
        preLaunchCtx.packageDir = packageDir;
        preLaunchCtx.sharedGameDir = sharedGameDir;
        preLaunchCtx.gameDir = gameDir;
        preLaunchCtx.minecraftVersion = minecraftVersion;
        preLaunchCtx.packagedLibrariesDir = packagedLibrariesDir;
        preLaunchCtx.versionInfo = versionInfo;
        LoaderBeforeLaunch(preLaunchCtx);

        const bool legacyOpenGlContext = CompareVersionNumbers(w2a(minecraftVersion), "1.17") < 0;
        SetEnvironmentVariableW(L"MC_LEGACY_OPENGL_CONTEXT", legacyOpenGlContext ? L"1" : L"0");
        WriteLogF(L"legacy OpenGL compatibility context=%d", legacyOpenGlContext ? 1 : 0);

        std::vector<std::wstring> jars;
        if (!versionInfo.loaderJar.empty()) {
            jars.push_back(versionInfo.loaderJar);
        }
        CollectManifestLibraryJars(effManifestPath, exeDir, packageDir, jars);
        jars.push_back(clientJar);
        WriteLogF(L"JAR count: %zu", jars.size());

        std::wstring cp;
        for (size_t i = 0; i < jars.size(); i++) {
            if (i > 0) cp += L";";
            cp += fwd(jars[i]);
        }
        WriteLog(L"Launching embedded JVM");
        const std::vector<std::wstring> launchLogPaths = {
            g_logDir + L"\\mc_launch.log",
            g_logDir + L"\\java_output.log",
            g_logDir + L"\\stderr_stream.log"
        };
        AuthScreenRenderer launchRendererInstance;
        AuthScreenRenderer* launchRenderer = nullptr;
        // mesa d3d12 needs exclusive CoreWindow swapchain ownership; holding a
        // launch-screen D3D11 swapchain during the run trips wglCreateContext err=183
        (void)launchRendererInstance;
        AuthUiState launchState;
        DeleteFileW((g_logDir + L"\\glfw_uwp.log").c_str());

        std::wstring loaderLabel = L"Minecraft";
        if (versionInfo.loader == L"fabric") {
            loaderLabel = L"Fabric";
        } else if (versionInfo.loader == L"neoforge") {
            loaderLabel = L"NeoForge";
        } else if (versionInfo.loader == L"forge" || versionInfo.loader == L"cleanroom") {
            loaderLabel = L"Forge";
        }

        if (std::chrono::steady_clock::now() + std::chrono::minutes(5) >= authConfig.expiresAt) {
            authConfigReady = ResolveLaunchAuthConfig(g_authWindow.Get(), authConfig);
            if (!authConfigReady) continue;
        }
        g_minecraftRunning.store(true);
        const bool jvmSpentBeforeLaunch = EmbeddedJvmAlreadyUsed();
        const std::wstring effLaunchVersion = versionInfo.launchVersion.empty() ? a2w(kFabricLaunchVersion) : versionInfo.launchVersion;
        const std::wstring effAssetIndex = versionInfo.assetIndex.empty() ? a2w(kMinecraftAssetIndex) : versionInfo.assetIndex;
        const bool launched = RunLaunchTaskWithLiveUi(
            launchRenderer,
            launchState,
            launchLogPaths,
            loaderLabel,
            [&](LaunchProgressCallback progress) {
                bandit::Session activity(exeDir, activeProfile);
                return RunEmbeddedMinecraft(
                    exeDir,
                    packageDir,
                    jreDir,
                    javaRuntime.packageRelativeDir,
                    javaRuntime.javaBasePatchName,
                    javaRuntime.zipfsPatchName,
                    javaRuntime.javaDesktopPatchName,
                    gameDir,
                    assetsDir,
                    nativesDir,
                    bundledModsDir,
                    userModsDir,
                    clientJar,
                    javaLog,
                    argsPath,
                    cp,
                    effLaunchVersion,
                    effAssetIndex,
                    minecraftVersion,
                    versionInfo.loader,
                    versionInfo.loaderVersion,
                    versionInfo.mainClass,
                    versionInfo.extraJvmArgs,
                    versionInfo.extraGameArgs,
                    versionInfo.neoFormVersion,
                    versionInfo.neoForgeInstallToolsVersion,
                    versionInfo.neoForgeBinaryPatcherVersion,
                    authConfig,
                    progress);
            });
        if (!launched) {
            g_minecraftRunning.store(false);
            WriteLog(L"Embedded JVM launch failed");
            AuthScreenRenderer failedRendererInstance;
            AuthScreenRenderer* failedRenderer = nullptr;
            if (failedRendererInstance.Initialize(g_authWindow.Get())) {
                failedRenderer = &failedRendererInstance;
            }
            AuthUiState failedState;
            const wchar_t* failedTitle = Tr(L"Launch failed");
            const wchar_t* failedDetail = Tr(L"Minecraft could not start. Check logs for details.");
            if (jvmSpentBeforeLaunch) {
                failedTitle = Tr(L"Restart the launcher");
                failedDetail = Tr(L"An earlier launch used this session's Java runtime. Close the launcher and open it again to play.");
            } else if (EmbeddedJvmAlreadyUsed()) {
                failedDetail = Tr(L"Minecraft could not start. Check logs for details. Close the launcher and open it again before trying another version.");
            }
            RenderPreparationProgress(
                failedRenderer,
                failedState,
                failedTitle,
                failedDetail,
                1.0f);
            SleepWithAuthUi(failedRenderer, failedState, 6000);
            continue;
        }
        g_minecraftRunning.store(false);
        WriteLog(L"Minecraft session ended; returning to main menu");
        SetCurrentDirectoryW(exeDir.c_str());
        PublishCoreWindowProperty(g_authWindow.Get());
        if (g_authWindow) {
            g_authWindow->Activate();
        }
        ProcessAuthUiEvents();
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        ProcessAuthUiEvents();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Uninitialize() override { return S_OK; }
};

class AppSource : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>, IFrameworkViewSource>
{
public:
    HRESULT STDMETHODCALLTYPE CreateView(IFrameworkView** view) override
    {
        return Make<App>().CopyTo(view);
    }
};

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    RoInitialize(RO_INIT_MULTITHREADED);

    ComPtr<ICoreApplication> coreApp;
    GetActivationFactory(
        HStringReference(RuntimeClass_Windows_ApplicationModel_Core_CoreApplication).Get(),
        &coreApp);
    RegisterLifecycleHandlers(coreApp.Get());
    coreApp->Run(Make<AppSource>().Get());
    RoUninitialize();
    return 0;
}
