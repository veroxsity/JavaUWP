[CmdletBinding()]
param(
    [string]$RepositoryRoot = (Split-Path -Parent $PSScriptRoot)
)

$ErrorActionPreference = "Stop"

$sourcePath = Join-Path $RepositoryRoot "glfw_shim\glfw_uwp.cpp"
$exportsPath = Join-Path $RepositoryRoot "glfw_shim\glfw_uwp.def"
$wglPath = Join-Path $RepositoryRoot "glfw_shim\wgl_backend.h"
$portingPath = Join-Path $RepositoryRoot "mesa-runtime\VULKAN_COREWINDOW_PORTING.md"

foreach ($path in @($sourcePath, $exportsPath, $wglPath, $portingPath)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Vulkan/CoreWindow contract test cannot find required file: $path"
    }
}

$source = Get-Content -LiteralPath $sourcePath -Raw
$exports = Get-Content -LiteralPath $exportsPath -Raw
$wgl = Get-Content -LiteralPath $wglPath -Raw
$porting = Get-Content -LiteralPath $portingPath -Raw

$checks = @(
    @{
        Name = "OpenGL CoreWindow WGL backend is compiled into the GLFW shim"
        Pass = ($source -match '#include "wgl_backend\.h"' -and $source -match 'CreateWglContext\s*\(')
    },
    @{
        Name = "GLFW window creation requires a real WGL context"
        Pass = ($source -match 'glfwCreateWindow\s*\([^)]*\)\s*\{[\s\S]{0,1800}?if\s*\(!CreateWglContext\(\)\)')
    },
    @{
        Name = "Context binding and frame presentation call WGL backend"
        Pass = ($source -match 'glfwMakeContextCurrent\s*\([^)]*\)\s*\{[\s\S]{0,1200}?wglb::MakeCurrent\(true\)' -and
            $source -match 'glfwSwapBuffers\s*\([^)]*\)\s*\{[\s\S]{0,1400}?wglb::Swap\(\)')
    },
    @{
        Name = "WGL backend resolves context, DC, and buffer swap entry points"
        Pass = ($wgl -match 'p_create\s*=.*wglCreateContext' -and $wgl -match 'p_makecur\s*=.*wglMakeCurrent' -and
            $wgl -match 'p_swap\s*=.*wglSwapBuffers' -and $wgl -match 'p_getdc\s*=.*GetDC')
    },
    @{
        Name = "Vulkan loader hook is exported from the shim"
        Pass = ($source -match 'glfwInitVulkanLoader\s*\(' -and $exports -match '(?m)^\s*glfwInitVulkanLoader\s*$')
    },
    @{
        Name = "Instance proc lookup forwards through the registered loader"
        Pass = ($source -match 'g_vulkan_get_instance_proc_address\s*\(\s*instance\s*,\s*name\s*\)')
    },
    @{
        Name = "Unsupported Vulkan presentation is not advertised"
        Pass = ($source -match 'glfwVulkanSupported\s*\(\s*void\s*\)\s*\{[\s\S]{0,500}?return\s+GLFW_FALSE\s*;')
    },
    @{
        Name = "No fake required instance extensions are returned"
        Pass = ($source -match 'glfwGetRequiredInstanceExtensions\s*\([^)]*\)\s*\{[\s\S]{0,300}?\*c\s*=\s*0\s*;[\s\S]{0,100}?return\s+NULL\s*;')
    },
    @{
        Name = "Surface creation fails closed with VK_ERROR_EXTENSION_NOT_PRESENT"
        Pass = ($source -match 'kVkErrorExtensionNotPresent\s*=\s*-7' -and $source -match 'glfwCreateWindowSurface\s*\([^)]*\)\s*\{[\s\S]{0,400}?return\s+kVkErrorExtensionNotPresent\s*;')
    },
    @{
        Name = "All Vulkan GLFW entry points are exported"
        Pass = (@("glfwVulkanSupported", "glfwGetInstanceProcAddress", "glfwGetPhysicalDevicePresentationSupport", "glfwCreateWindowSurface", "glfwGetRequiredInstanceExtensions") | Where-Object { $exports -notmatch "(?m)^\s*$($_)\s*$" }).Count -eq 0
    },
    @{
        Name = "Porting guide documents CoreWindow versus HWND constraint"
        Pass = ($porting -match 'ICoreWindow' -and $porting -match 'HWND' -and $porting -match 'Dozen')
    }
)

$failed = @($checks | Where-Object { -not $_.Pass })
foreach ($check in $checks) {
    if ($check.Pass) {
        Write-Host "[PASS] $($check.Name)" -ForegroundColor Green
    } else {
        Write-Host "[FAIL] $($check.Name)" -ForegroundColor Red
    }
}

if ($failed.Count -gt 0) {
    throw "$($failed.Count) Vulkan/CoreWindow contract check(s) failed."
}

Write-Host "Vulkan/CoreWindow contract checks passed. This validates safe capability reporting only; it does not claim Vulkan presentation support."
