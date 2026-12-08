# Rebuilds the committed test modules for dbghelptest. Only when the sources change: the
# expected files hold what the DLL reads from these exact binaries.
#   dw64.dll           DWARF 5, -O2: inlines, C++ names, three units
#   dw64-dwarf4.dll    the same with DWARF 4
#   dw64-nodwarf.dll   no DWARF, only the COFF symbol table
#   dw64-stripped.dll  exports only
#   dw32*.dll          32-bit, with and without DWARF
# Needs MSYS2's ucrt64 and mingw32 compilers.
$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
$out = Join-Path $env:TEMP "dw-build-$PID"
New-Item -ItemType Directory -Force $out | Out-Null
# Units by relative name, so DWARF has /dw/main.cpp and the like.
Set-Location $src

function Build-Module([string]$bin, [string]$name, [string[]]$flags, [string]$entry) {
	$env:PATH = "$bin;$env:PATH"
	$common = @('-O2', '-fno-exceptions', '-fno-asynchronous-unwind-tables',
		"-ffile-prefix-map=$($src -replace '\\', '/')=/dw", "-ffile-prefix-map=$src=/dw")
	$objs = @()
	foreach ($unit in 'main.cpp', 'util.cpp', 'c.c') {
		$obj = Join-Path $out "$name-$unit.o"
		$cc, $lang = if ($unit -like '*.c') { 'gcc', @() } else { 'g++', @('-fno-rtti') }
		& "$bin\$cc" @common @lang @flags -c $unit -o $obj
		if ($LASTEXITCODE) { throw "$cc $unit failed" }
		$objs += $obj
	}
	& "$bin\g++" -shared -nostdlib "-Wl,-e,$entry" '-Wl,--no-insert-timestamp' @flags @objs -lgcc `
		-o (Join-Path $src "$name.dll")
	if ($LASTEXITCODE) { throw "link $name failed" }
}

$x64 = 'C:\msys64\ucrt64\bin'
$x86 = 'C:\msys64\mingw32\bin'
Build-Module $x64 'dw64' @('-g') 'dll_entry'
Build-Module $x64 'dw64-dwarf4' @('-gdwarf-4') 'dll_entry'
Build-Module $x64 'dw64-nodwarf' @('-g0') 'dll_entry'
Build-Module $x64 'dw64-stripped' @('-g0', '-s') 'dll_entry'
Build-Module $x86 'dw32' @('-g') '_dll_entry@12'
Build-Module $x86 'dw32-nodwarf' @('-g0') '_dll_entry@12'
Remove-Item -Recurse -Force $out
