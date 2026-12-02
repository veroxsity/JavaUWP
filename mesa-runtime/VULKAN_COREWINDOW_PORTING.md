# Vulkan / CoreWindow porting requirements

## Current status

Minecraft 26.2, 26.3 and 26.4 use the same GLFW CoreWindow shim. The shim
forwards Vulkan procedure lookup when LWJGL supplies a loader callback, but it
does not currently implement Vulkan window-system integration (WSI).

The current implementation deliberately reports Vulkan presentation as
unsupported. It returns no required instance extensions, reports no physical
device presentation support, and rejects surface creation with
`VK_ERROR_EXTENSION_NOT_PRESENT`. OpenGL through the existing WGL/Mesa path
remains the supported renderer.

## Why a loader and ICD are insufficient

Mesa Dozen translates Vulkan commands to D3D12, but an ICD and a loader do not
automatically provide a presentation surface. The app's window is a WinRT
`ICoreWindow`, not a Win32 `HWND`. A Win32 surface implementation must not
reinterpret the COM interface pointer as an HWND or advertise
`VK_KHR_win32_surface` on that basis.

A working implementation needs a complete, tested path connecting Vulkan
images to the app's actual UWP presentation target. That may require changes
inside the Dozen/Mesa WSI implementation as well as the launcher shim; simply
adding GLFW exports or setting `glfwVulkanSupported()` to true is not enough.

## Required implementation and acceptance checks

1. Confirm the Xbox UWP app model exposes a supported D3D12/DXGI presentation
   route for the active CoreWindow and target OS build.
2. Implement or integrate a Dozen WSI backend that can create a Vulkan surface
   for that route and present acquired Vulkan images without treating
   ICoreWindow as HWND.
3. Ensure the ICD advertises only the instance/device extensions and
   presentation capabilities actually implemented by that backend.
4. Implement the matching GLFW surface creation and presentation-support
   queries; preserve correct Vulkan ABI and VkResult values.
5. Test on Xbox Series S|X: instance creation, physical-device enumeration,
   surface creation, swapchain creation, acquire/present, resize/lifecycle,
   and Minecraft startup/rendering for 26.2, 26.3 and 26.4.
6. Keep OpenGL as the fallback until all acceptance checks pass.

Do not enable Vulkan capability reporting based only on the presence of
`vulkan-1.dll`, `vulkan_dzn.dll`, or an ICD manifest.
