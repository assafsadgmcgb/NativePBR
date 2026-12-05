param(
    [string]$ShaderDirectory = (Join-Path $PSScriptRoot '../build/staging/SKSE/Plugins/NativePBR')
)

$ErrorActionPreference = 'Stop'
if (-not ('NativePbr.ShaderCreation' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

namespace NativePbr
{
    public static class ShaderCreation
    {
        [DllImport("d3d11.dll", ExactSpelling = true)]
        private static extern int D3D11CreateDevice(
            IntPtr adapter, uint driverType, IntPtr software, uint flags,
            IntPtr levels, uint levelCount, uint sdkVersion, out IntPtr device,
            out uint featureLevel, out IntPtr context);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        private delegate int CreatePixelShader(IntPtr device, byte[] content, UIntPtr length,
            IntPtr linkage, out IntPtr shader);

        public static void Check(byte[][] bytecode)
        {
            const uint warp = 5;
            const uint sdk = 7;
            int result = D3D11CreateDevice(IntPtr.Zero, warp, IntPtr.Zero, 0, IntPtr.Zero, 0, sdk,
                out IntPtr device, out uint featureLevel, out IntPtr context);
            try
            {
                Marshal.ThrowExceptionForHR(result);
                if (featureLevel < 0xb000) throw new InvalidOperationException("D3D feature level 11 is required.");
                IntPtr table = Marshal.ReadIntPtr(device);
                var create = Marshal.GetDelegateForFunctionPointer<CreatePixelShader>(
                    Marshal.ReadIntPtr(table, 15 * IntPtr.Size));
                foreach (byte[] shader in bytecode)
                {
                    IntPtr handle = IntPtr.Zero;
                    try
                    {
                        result = create(device, shader, (UIntPtr)shader.Length, IntPtr.Zero, out handle);
                        Marshal.ThrowExceptionForHR(result);
                        if (handle == IntPtr.Zero) throw new InvalidOperationException("Null D3D11 pixel shader.");
                    }
                    finally
                    {
                        if (handle != IntPtr.Zero) Marshal.Release(handle);
                    }
                }
            }
            finally
            {
                if (context != IntPtr.Zero) Marshal.Release(context);
                if (device != IntPtr.Zero) Marshal.Release(device);
            }
        }
    }
}
'@
}

$files = @(Get-ChildItem -LiteralPath $ShaderDirectory -File -Filter '*.cso')
if ($files.Count -eq 0) { throw 'No shader files to verify.' }
$bytecode = [byte[][]]::new($files.Count)
for ($i = 0; $i -lt $files.Count; $i++) { $bytecode[$i] = [IO.File]::ReadAllBytes($files[$i].FullName) }
[NativePbr.ShaderCreation]::Check($bytecode)
"Direct3D 11 WARP created all $($files.Count) pixel shaders."
