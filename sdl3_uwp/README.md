# SDL3 UWP runtime

## Prebuilt DLL (used by the launcher)

The launcher does not compile SDL3. Place the supplied prebuilt binary at:

`sdl3_uwp/SDL3-UWP.dll`

During packaging, `build.ps1` copies that file to:

`staging/package/natives/SDL3.dll`

The copy is renamed to `SDL3.dll` because that is the runtime library name expected by native loading. No SDL3 build step runs, and the existing GLFW shim is preserved.

The build fails clearly for Minecraft 26.3+ if the prebuilt DLL is missing. The binary must be committed at the path above for GitHub Actions builds to package it.

## GLFW compatibility boundary

The current Minecraft launch path still uses the existing GLFW shim. Merely placing SDL3 in `natives` does not redirect LWJGL GLFW calls to SDL3. The SDL3 DLL is packaged as a native runtime dependency for code that loads SDL3 directly.

## License

See `SDL3-UWP-LICENSE.txt`.
