param([string]$Name = 'ListenAudio.exe')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$repo = Join-Path (Split-Path -Parent $root) 'external/fxsound'
$tools = & 'C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe' -latest -products '*' -property installationPath
& "$tools/MSBuild/Current/Bin/MSBuild.exe" "$repo/dsp/DfxDsp.vcxproj" /p:Configuration=Release /p:Platform=x64 /m /v:q /nologo
if ($LASTEXITCODE) { throw 'FxSound DSP build failed' }
& "$tools/MSBuild/Current/Bin/MSBuild.exe" "$repo/audiopassthru/audiopassthru.vcxproj" /p:Configuration=Release /p:Platform=x64 /m /v:q /nologo
if ($LASTEXITCODE) { throw 'FxSound support library build failed' }
$compile = '"' + $tools + '\VC\Auxiliary\Build\vcvars64.bat" && cl /nologo /std:c++17 /EHsc /O2 /MT /I "' + $repo + '\dsp\include" "' + $PSScriptRoot + '\audio.cpp" /Fe:"' + $PSScriptRoot + '\ListenAudio.exe" /Fo:"' + $PSScriptRoot + '\audio.obj" /link "' + $repo + '\lib\Release-x64\DfxDsp.lib" "' + $repo + '\lib\Release-x64\audiopassthru.lib" ole32.lib runtimeobject.lib propsys.lib uuid.lib advapi32.lib user32.lib winmm.lib shell32.lib shlwapi.lib version.lib'
$compile = $compile.Replace('ListenAudio.exe', $Name).Replace('/EHsc', '/EHsc /I "' + $repo + '\audiopassthru\include"') + ' Mmdevapi.lib Avrt.lib Setupapi.lib Newdev.lib Cfgmgr32.lib'
& cmd.exe /d /s /c $compile
if ($LASTEXITCODE) { throw 'Listen audio bridge build failed' }
