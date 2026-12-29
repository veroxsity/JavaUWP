# BanditVault Native Compatibility (experimental)

This directory contains an x64 UWP-oriented compatibility module for optional
Windows performance-counter APIs used by Java/JNA dependencies such as OSHI.

- Build artifact: \`BanditVaultPdhShim.dll\`.
- Package alias: \`runtime/native-compat/Pdh.dll\`. The launcher loads this
  exact package-relative path before starting the JVM, so JNA's later
  \`Native.load("Pdh", ...)\` request can bind to the already-loaded module.
- PDH queries report \`PDH_NO_DATA\`; the shim does not fabricate CPU, memory,
  or process measurements. It implements the enumeration/query entry points
  used by OSHI so optional telemetry can degrade gracefully.

## System DLL safety

The packaged \`Pdh.dll\` exists only under the private
\`runtime/native-compat\` package directory and is loaded by an explicit
package-relative preload. That directory is not added to \`PATH\`,
\`java.library.path\`, or JNA's global search path.

Do not ship a custom \`Ole32.dll\` or place system-name compatibility DLLs
beside the JVM, Minecraft natives, or graphics libraries. Windows COM/WinRT
must continue to resolve to the operating-system implementation.

## Build

Build the uniquely named shim artifact with CMake 3.21+ and the Visual Studio
C++ tools / Windows 10 SDK:

\`\`\`powershell
.\build_native_compat.ps1 -OutputDir .\out
\`\`\`

The script configures the Visual Studio x64 generator for the Windows Store
(UWP) target and writes \`BanditVaultPdhShim.dll\`. The main packaging script
copies it to the private package alias described above.

This is not a complete PDH implementation. It deliberately returns
\`PDH_NO_DATA\` for optional performance-counter queries.
