// Experimental Xbox/UWP PDH compatibility shim.
// Built as BanditVaultPdhShim.dll; it does NOT replace Windows Pdh.dll.
// Performance-counter queries report PDH_NO_DATA so callers can disable optional
// hardware telemetry without receiving fabricated CPU/memory measurements.

#include <windows.h>

#define MGB_PDH_EXPORT extern "C" __declspec(dllexport)

typedef LONG PDH_STATUS;
typedef HANDLE PDH_HQUERY;
typedef HANDLE PDH_HCOUNTER;

#ifndef PDH_NO_DATA
#define PDH_NO_DATA ((PDH_STATUS)0x800007D5L)
#endif
#ifndef PDH_CSTATUS_NO_OBJECT
#define PDH_CSTATUS_NO_OBJECT ((PDH_STATUS)0xC0000BB8L)
#endif

// ABI-compatible with PDH_FMT_COUNTERVALUE on x64: DWORD status followed by
// an 8-byte union. Keep this local to avoid depending on pdh.h.
struct MGB_PDH_FMT_COUNTERVALUE {
    DWORD CStatus;
    union {
        LONG longValue;
        double doubleValue;
        LONGLONG largeValue;
        LPCWSTR wideStringValue;
        LPCSTR ansiStringValue;
    } value;
};

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhOpenQueryW(LPCWSTR, DWORD_PTR, PDH_HQUERY* query)
{
    if (query) *query = nullptr;
    return PDH_NO_DATA;
}
MGB_PDH_EXPORT PDH_STATUS WINAPI PdhOpenQueryA(LPCSTR, DWORD_PTR, PDH_HQUERY* query)
{
    if (query) *query = nullptr;
    return PDH_NO_DATA;
}
MGB_PDH_EXPORT PDH_STATUS WINAPI PdhAddCounterW(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER* counter)
{
    if (counter) *counter = nullptr;
    return PDH_NO_DATA;
}
MGB_PDH_EXPORT PDH_STATUS WINAPI PdhAddEnglishCounterW(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER* counter)
{
    if (counter) *counter = nullptr;
    return PDH_NO_DATA;
}
MGB_PDH_EXPORT PDH_STATUS WINAPI PdhEnumObjectItemsW(
    LPCWSTR, LPCWSTR, LPCWSTR,
    LPWSTR, LPDWORD counterChars,
    LPWSTR, LPDWORD instanceChars,
    DWORD, DWORD)
{
    if (counterChars) *counterChars = 0;
    if (instanceChars) *instanceChars = 0;
    return PDH_NO_DATA;
}

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhEnumObjectItemsA(
    LPCSTR, LPCSTR, LPCSTR,
    LPSTR, LPDWORD counterChars,
    LPSTR, LPDWORD instanceChars,
    DWORD, DWORD)
{
    if (counterChars) *counterChars = 0;
    if (instanceChars) *instanceChars = 0;
    return PDH_NO_DATA;
}

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhCollectQueryData(PDH_HQUERY) { return PDH_NO_DATA; }
MGB_PDH_EXPORT PDH_STATUS WINAPI PdhCollectQueryDataEx(PDH_HQUERY, DWORD, HANDLE) { return PDH_NO_DATA; }

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhGetFormattedCounterValue(
    PDH_HCOUNTER, DWORD, DWORD* type, MGB_PDH_FMT_COUNTERVALUE* value)
{
    if (type) *type = 0;
    if (value) {
        ZeroMemory(value, sizeof(*value));
        value->CStatus = (DWORD)PDH_CSTATUS_NO_OBJECT;
    }
    return PDH_NO_DATA;
}

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhGetFormattedCounterArrayW(
    PDH_HCOUNTER, DWORD, LPDWORD bufferSize, LPDWORD itemCount, LPVOID)
{
    if (bufferSize) *bufferSize = 0;
    if (itemCount) *itemCount = 0;
    return PDH_NO_DATA;
}

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhCloseQuery(PDH_HQUERY) { return 0; }

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhMakeCounterPathW(
    LPVOID, LPWSTR pathBuffer, LPDWORD charCount, DWORD)
{
    if (pathBuffer && charCount && *charCount) pathBuffer[0] = L'\\0';
    if (charCount) *charCount = 0;
    return PDH_NO_DATA;
}

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhLookupPerfNameByIndexW(
    LPCWSTR, DWORD, LPWSTR nameBuffer, LPDWORD charCount)
{
    if (nameBuffer && charCount && *charCount) nameBuffer[0] = L'\\0';
    if (charCount) *charCount = 0;
    return PDH_NO_DATA;
}

MGB_PDH_EXPORT PDH_STATUS WINAPI PdhLookupPerfIndexByNameW(
    LPCWSTR, LPCWSTR, LPDWORD index)
{
    if (index) *index = 0;
    return PDH_NO_DATA;
}
