param(
    [string]$Source = (Join-Path $PSScriptRoot '../shaders/CompileProbe.hlsl'),
    [string]$EntryPoint = 'Main',
    [string]$Output = (Join-Path $PSScriptRoot '../build/CompileProbe.cso'),
    [switch]$LoadCompilerOnly,
    [ValidateSet('ps_5_0','cs_5_0')][string]$Target = 'ps_5_0'
)

$ErrorActionPreference = 'Stop'
if (-not ('NativePbr.ShaderCompiler' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;

namespace NativePbr
{
    public static class ShaderCompiler
    {
        [DllImport("d3dcompiler_47.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
        private static extern int D3DCompileFromFile(
            string path, IntPtr defines, IntPtr include,
            [MarshalAs(UnmanagedType.LPStr)] string entry,
            [MarshalAs(UnmanagedType.LPStr)] string target,
            uint flags, uint effectFlags, out IntPtr bytecode, out IntPtr diagnostics);

        [DllImport("d3dcompiler_47.dll", ExactSpelling = true)]
        private static extern int D3DDisassemble(
            byte[] bytes, UIntPtr size, uint flags, IntPtr comments, out IntPtr disassembly);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        private delegate IntPtr GetBufferPointer(IntPtr blob);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        private delegate UIntPtr GetBufferSize(IntPtr blob);

        private static T Method<T>(IntPtr blob, int index) where T : Delegate
        {
            IntPtr table = Marshal.ReadIntPtr(blob);
            return Marshal.GetDelegateForFunctionPointer<T>(Marshal.ReadIntPtr(table, index * IntPtr.Size));
        }

        public static string Disassemble(byte[] bytes)
        {
            int result = D3DDisassemble(bytes, (UIntPtr)bytes.Length, 0, IntPtr.Zero, out IntPtr text);
            try
            {
                Marshal.ThrowExceptionForHR(result);
                return Marshal.PtrToStringAnsi(Method<GetBufferPointer>(text, 3)(text));
            }
            finally
            {
                if (text != IntPtr.Zero) Marshal.Release(text);
            }
        }

        public static void Compile(string path, string entry, string output, string target)
        {
            const uint strict = 1u << 11;
            const uint warningsAsErrors = 1u << 18;
            int result = D3DCompileFromFile(path, IntPtr.Zero, new IntPtr(1), entry,
                target, strict | warningsAsErrors, 0, out IntPtr code, out IntPtr diagnostics);
            try
            {
                if (result < 0)
                {
                    string message = diagnostics != IntPtr.Zero
                        ? Marshal.PtrToStringAnsi(Method<GetBufferPointer>(diagnostics, 3)(diagnostics))
                        : "D3DCompileFromFile failed with HRESULT 0x" + result.ToString("X8");
                    throw new InvalidOperationException(message);
                }

                int length = checked((int)Method<GetBufferSize>(code, 4)(code).ToUInt64());
                var buffer = new byte[length];
                Marshal.Copy(Method<GetBufferPointer>(code, 3)(code), buffer, 0, length);
                Directory.CreateDirectory(Path.GetDirectoryName(output));
                File.WriteAllBytes(output, buffer);
            }
            finally
            {
                if (diagnostics != IntPtr.Zero) Marshal.Release(diagnostics);
                if (code != IntPtr.Zero) Marshal.Release(code);
            }
        }
    }
}
'@
}

if ($LoadCompilerOnly) { return }
$sourcePath = (Resolve-Path -LiteralPath $Source).ProviderPath
$outputPath = [System.IO.Path]::GetFullPath($Output)
[NativePbr.ShaderCompiler]::Compile($sourcePath, $EntryPoint, $outputPath, $Target)
Get-Item -LiteralPath $outputPath | Select-Object FullName, Length
