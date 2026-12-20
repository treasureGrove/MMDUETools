param(
    [Parameter(Mandatory=$true)][string]$EngineDir,
    [Parameter(Mandatory=$true)][string]$OutputRoot,
    [string]$PluginFile = (Join-Path $PSScriptRoot '../Ue5MMDTools.uplugin'),
    [string]$SharedDataCachePath,
    [switch]$BuildOnly
)
$ErrorActionPreference = 'Stop'
$engine_root = [IO.Path]::GetFullPath($EngineDir)
$plugin_file = (Resolve-Path -LiteralPath $PluginFile).Path
$plugin_root = Split-Path -Parent $plugin_file
$output_root = [IO.Path]::GetFullPath($OutputRoot)
function Test-Under([string]$Child, [string]$Parent) {
    return $Child.TrimEnd('\','/').StartsWith($Parent.TrimEnd('\','/') + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)
}
# UAT 会清空 Package；只允许从不存在的新目录开始，不能覆盖既有发行物。
if ((Test-Path -LiteralPath $output_root) -or
    (Test-Under $output_root $plugin_root) -or (Test-Under $plugin_root $output_root) -or
    (Test-Under $output_root $engine_root) -or (Test-Under $engine_root $output_root) -or
    $output_root -eq $plugin_root -or $output_root -eq $engine_root) {
    throw 'OutputRoot 必须是插件与引擎之外尚不存在的新目录。'
}
$ancestor = Split-Path -Parent $output_root
while ($ancestor) {
    if (Test-Path -LiteralPath $ancestor) {
        if ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'OutputRoot 的上级目录不能是链接或目录联接；UAT 会清理 Package，必须保证实际目标位置。'
        }
    }
    $parent = Split-Path -Parent $ancestor
    if ($parent -eq $ancestor) { break }
    $ancestor = $parent
}
# 输入路径也拒绝别名，避免真实插件目录经 junction 别名绕过上述隔离比较。
foreach ($source_path in @($plugin_file, $engine_root)) {
    $source_ancestor = $source_path
    while ($source_ancestor) {
        if ((Test-Path -LiteralPath $source_ancestor) -and
            ((Get-Item -LiteralPath $source_ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'PluginFile 和 EngineDir 的路径不能经过链接或目录联接；请提供实际路径。'
        }
        $source_parent = Split-Path -Parent $source_ancestor
        if ($source_parent -eq $source_ancestor) { break }
        $source_ancestor = $source_parent
    }
}
$version = Get-Content -LiteralPath (Join-Path $engine_root 'Engine/Build/Build.version') -Raw | ConvertFrom-Json
$supported = @('5.8.3-58210709', '5.8.4-58902052')
if ("$($version.MajorVersion).$($version.MinorVersion).$($version.PatchVersion)-$($version.Changelist)" -notin $supported) {
    throw "当前版本未登记，支持 $($supported -join '、')。"
}
New-Item -ItemType Directory -Path $output_root | Out-Null
$package_dir = Join-Path $output_root 'Ue5MMDTools'
$report = [ordered]@{ schema='mmd.endfield.plugin-distribution.v1'; captured_at=(Get-Date).ToString('o'); plugin=$plugin_file; engine=$engine_root; expected_backend_patch='mmd-native-bsdf-v15-style-profiles'; expected_global_shader_protocol=15; expected_graph_version=7; expected_face_data_version=5; expected_skin_profile_layout=42; build_plugin_verified=$false; payload_files_verified=$false; skin_response_sources_verified=$false; clean_host_adapter_verified=$false; rendering_verified=$false; cooked_runtime_verified=$false }
function Save-Report { $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output_root 'distribution.json') -Encoding utf8 }
try {
    & (Join-Path $engine_root 'Engine/Build/BatchFiles/RunUAT.bat') BuildPlugin "-Plugin=$plugin_file" "-Package=$package_dir" -TargetPlatforms=Win64 -HostPlatforms=Win64 -WaitForUATMutex -UTF8Output *> (Join-Path $output_root 'build-plugin.log')
    if ($LASTEXITCODE -ne 0) { throw "BuildPlugin 失败，exit=$LASTEXITCODE，见 build-plugin.log。" }
    $report.build_plugin_verified = $true
    $required = @(
        'Ue5MMDTools.uplugin', 'LICENSE', 'Binaries/Win64/UnrealEditor-Ue5MMDTools.dll',
        'Binaries/Win64/UnrealEditor-Ue5MMDToolsEditor.dll',
        'ThirdParty/Bullet/include/btBulletDynamicsCommon.h',
        'ThirdParty/Bullet/lib/BulletCollision.lib', 'ThirdParty/Bullet/lib/BulletDynamics.lib',
        'ThirdParty/Bullet/lib/BulletSoftBody.lib', 'ThirdParty/Bullet/lib/LinearMath.lib',
        'Source/Ue5MMDTools/Ue5MMDTools.Build.cs',
        'Shaders/TMMDShader/TMMDStudioSurface.usf', 'Scripts/mmd_studio.py',
        'Docs/MMD_STUDIO_WORKBENCH.md', 'Docs/STUDIO_LOOKS.md',
        'Resources/PreviewMotions/README.md', 'Resources/PreviewMotions/MMDAgent/source_manifest.json',
        'Shaders/Core/TMMDEndfieldNativePayload.ush', 'Shaders/Core/TMMDEndfieldNativeBSDF.ush',
        'Shaders/Core/TMMDInfinityNikkiNative.ush', 'Shaders/Core/TMMDInfinityNikkiResponse.ush',
        'Shaders/Core/TMMDInfinityNikkiGeometry.ush',
        'Shaders/Core/TMMDEndfieldSkinMaterial.ush',
        'Shaders/Core/TMMDEndfieldSkinResponse.ush',
        'Source/Ue5MMDTools/Private/Rendering/MMDEndfieldSkinLutData.inl',
        'Docs/ENDFIELD_SKIN_MATERIAL_GUIDE.md', 'Docs/ENDFIELD_PLUGIN_DISTRIBUTION.md',
        'Docs/ENDFIELD_FACE_SHADOW_GUIDE.md', 'Docs/ENDFIELD_NATIVE_RENDERING_GUIDE.md',
        'Docs/Screenshots/2026-10-16-endfield-cast-clean/README.md',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Opaque.uasset',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Masked.uasset',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Translucent.uasset',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Outline.uasset',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Face_Opaque.uasset',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Face_Masked.uasset',
        'Content/Stages/Materials/EndfieldV2/M_MMD_EndfieldV2_Face_Translucent.uasset',
        'Content/Stages/Presets/EndfieldV2/DA_Render_EndfieldV2.uasset'
    )
    $toon_dir = 'Content/Resources/StudioToon'
    $toon_files = @('SM_StudioSweep', 'M_StudioPaper', 'M_MMD_Studio_Opaque', 'M_MMD_Studio_Masked', 'M_MMD_Studio_Translucent')
    foreach ($name in @('Cel','Indigo','Gouache','Peach','Porcelain','InkHair','SilkHair','Cotton','Velvet','Satin','Silver','Champagne','Lacquer','Pearl','Gem','Iris')) {
        $toon_files += "TP_Studio_$name"
        foreach ($blend in @('Opaque','Masked','Translucent')) { $toon_files += "MI_Studio_${name}_$blend" }
    }
    $required += @($toon_files | ForEach-Object { "$toon_dir/$_.uasset" })
    $file_hashes = [ordered]@{}
    foreach ($relative in $required) {
        $file = Join-Path $package_dir $relative
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "发行包缺少必需文件：$relative" }
        $file_hashes[$relative] = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
    }
    $report.files = $file_hashes
    foreach ($relative in @('Shaders/Core/TMMDEndfieldSkinResponse.ush', 'Source/Ue5MMDTools/Private/Rendering/MMDEndfieldSkinLutData.inl')) {
        $source_hash = (Get-FileHash -LiteralPath (Join-Path $plugin_root $relative) -Algorithm SHA256).Hash
        if ($file_hashes[$relative] -ne $source_hash) { throw "皮肤响应发行源码与本次源文件不一致：$relative" }
    }
    $report.skin_response_sources_verified = $true
    foreach ($name in $toon_files) {
        $relative = "$toon_dir/$name.uasset"
        if ($file_hashes[$relative] -ne (Get-FileHash -LiteralPath (Join-Path $plugin_root $relative) -Algorithm SHA256).Hash) {
            throw "工作台材质或背景与本次源资产不一致：$relative"
        }
    }
    $report.studio_assets_verified = $toon_files.Count
    # 只放行仓库清单列明的四个展示动作，同时核对原始授权和署名文件。
    $preview_root = 'Resources/PreviewMotions/MMDAgent'
    $manifest = Get-Content -LiteralPath (Join-Path $plugin_root "$preview_root/source_manifest.json") -Raw | ConvertFrom-Json
    if ($manifest.license -ne 'CC-BY-3.0' -or
        $file_hashes["$preview_root/source_manifest.json"] -ne (Get-FileHash -LiteralPath (Join-Path $plugin_root "$preview_root/source_manifest.json") -Algorithm SHA256).Hash) {
        throw '展示动作来源清单不一致。'
    }
    $allowed = @('mei_wait/mei_wait.vmd','mei_breath/mei_breath.vmd','mei_idle/mei_idle_think.vmd','mei_idle/mei_idle_touch_clothes.vmd')
    $preview_files = @($allowed)
    foreach ($dir in @('mei_wait','mei_breath','mei_idle')) { $preview_files += @("$dir/README.txt","$dir/COPYRIGHT.txt") }
    foreach ($path in $preview_files) {
        $entry = @($manifest.files | Where-Object { $_.path -ceq $path })
        $file = Join-Path $package_dir "$preview_root/$path"
        if ($entry.Count -ne 1 -or $entry[0].modified -ne $false -or
            (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $entry[0].sha256) { throw "展示动作或许可不匹配：$path" }
    }
    $allowed_paths = @($allowed | ForEach-Object { [IO.Path]::GetFullPath((Join-Path $package_dir "$preview_root/$_")) })
    $sample_files = @(Get-ChildItem -LiteralPath (Join-Path $package_dir 'Resources') -File -Recurse |
        Where-Object { $_.Extension.ToLowerInvariant() -in @('.pmx','.pmd','.vmd','.vrm') -and $_.FullName -notin $allowed_paths })
    if ($sample_files.Count -ne 0) { throw '发行包包含仅用于本机验证的模型或动作。请检查 FilterPlugin 的 Resources 白名单。' }
    $report.sample_models_and_motions_excluded = $true
    $report.licensed_preview_motions_verified = $allowed.Count
    $report.payload_files_verified = $true
    if (-not $BuildOnly) {
        $host_dir = Join-Path $output_root 'CleanHost'
        $host_plugins = Join-Path $host_dir 'Plugins'
        New-Item -ItemType Directory -Path $host_plugins | Out-Null
        Copy-Item -LiteralPath $package_dir -Destination (Join-Path $host_plugins 'Ue5MMDTools') -Recurse
        # 仅在新建的测试副本移出这一私有源码，确认二进制启动不依赖它；发行原包保留源码。
        $private_source = Join-Path $host_plugins 'Ue5MMDTools/Source/Ue5MMDTools/Private/Materials/MaterialExpressionMMDEndfieldNativePayload.cpp'
        if (Test-Path -LiteralPath $private_source -PathType Leaf) {
            Move-Item -LiteralPath $private_source -Destination (Join-Path $output_root 'payload-expression-source-reference.cpp')
        }
        $report.private_expression_source_available_in_probe = Test-Path -LiteralPath $private_source -PathType Leaf
        $host_project = Join-Path $host_dir 'EndfieldPluginHost.uproject'
        '{"FileVersion":3,"Plugins":[{"Name":"Ue5MMDTools","Enabled":true}]}' | Set-Content -LiteralPath $host_project -Encoding utf8
        $probe_dir = Join-Path $output_root 'adapter'
        $arguments = @($host_project, '-run=MMDEndfieldNativeBackendProbe', '-AdapterOnly',
            '-MMDEndfieldNativeBackend', '-MMDEndfieldNativeBackendMode=2', '-RenderOffscreen',
            '-DisablePlugins=RenderDocPlugin,AndroidFileServer','-AllowCommandletRendering','-d3d12','-sm6','-unattended','-nopause','-nosplash','-nosound','-NoCrashDialog','-stdout','-UTF8Output',
            "-OutDir=$probe_dir", "-Report=$probe_dir/report.json", "-abslog=$output_root/clean-host.log",
            '-ini:Engine:[/Script/Engine.RendererSettings]:r.Substrate=True,[/Script/Engine.RendererSettings]:r.Substrate.Experimental.ToonUnifiedDiffuse=0,[/Script/Engine.RendererSettings]:r.Substrate.ProjectGBufferFormat=1,[/Script/Engine.RendererSettings]:r.Shadow.Virtual.Enable=1,[ConsoleVariables]:r.Substrate.ToonProfile.Resolution=256,[/Script/WindowsTargetPlatform.WindowsTargetSettings]:D3D12TargetedShaderFormats=PCD3D_SM6,[DevOptions.Shaders]:NumUnusedShaderCompilingThreads=12,[DevOptions.Shaders]:PercentageUnusedShaderCompilingThreads=60')
        if ($SharedDataCachePath) {
            $arguments += @('-ddc=InstalledNoZenLocalFallback', "-LocalDataCachePath=$([IO.Path]::GetFullPath($SharedDataCachePath))")
            $report.shared_data_cache = [IO.Path]::GetFullPath($SharedDataCachePath)
        }
        & (Join-Path $engine_root 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe') @arguments *> (Join-Path $output_root 'clean-host.stdout.txt')
        if ($LASTEXITCODE -ne 0) { throw "干净项目探针失败，exit=$LASTEXITCODE，见 clean-host.log。" }
        $probe = Get-Content -LiteralPath (Join-Path $probe_dir 'report.json') -Raw | ConvertFrom-Json
        if (-not $probe.backend_success -or -not $probe.adapter_only -or $probe.draw_verified -or -not $probe.published_materials_compile_verified) { throw '干净项目探针没有返回预期的适配器和已发布材质编译验证报告。' }
        if ([int]$probe.expected_global_shader_protocol -ne $report.expected_global_shader_protocol -or [int]$probe.global_shader_protocol -ne $report.expected_global_shader_protocol -or -not $probe.global_shader_protocol_verified) { throw "干净项目未验证协议 $($report.expected_global_shader_protocol)。" }
        $report.clean_host_global_shader_protocol = [int]$probe.global_shader_protocol
        if (@($probe.published_materials).Count -ne 7) { throw '预期校验七个父材质（含脸部三种透明模式和专用描边），报告数量不符。' }
        foreach ($material in $probe.published_materials) {
            if (-not $material.shader_map_ready -or -not $material.compilation_finished -or
                -not $material.compiled_successfully -or -not $material.compilation_finalized -or
                -not $material.rendering_valid -or $material.shader_count -le 0 -or @($material.compile_errors).Count -ne 0) {
                throw "已发布材质没有完成有效编译：$($material.asset)"
            }
        }
        $report.clean_host_adapter_verified = $true
        # 在同一干净宿主只读加载工作台材质，不能用重新生成掩盖发行包漏项。
        $studio_log = Join-Path $output_root 'clean-host-studio.log'
        $studio_arguments = @($arguments | Where-Object { $_ -notmatch '^-(run=|AdapterOnly$|OutDir=|Report=|abslog=)' })
        $studio_arguments += @('-run=MMDStudioToon', "-abslog=$studio_log")
        & (Join-Path $engine_root 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe') @studio_arguments *> (Join-Path $output_root 'clean-host-studio.stdout.txt')
        if ($LASTEXITCODE -ne 0 -or -not (Select-String -LiteralPath $studio_log -SimpleMatch 'Verified 69 assets, 16 presets, 3 masters + paper backdrop. Saved=0' -Quiet)) {
            throw "干净项目工作台材质检查失败，见 $studio_log"
        }
        $report.clean_host_studio_verified = $true
    }
    Save-Report
    Write-Output "发行结构验证通过：$output_root；画质与 Cooked 运行需独立验证。"
} catch {
    $report.error = $_.Exception.Message
    Save-Report
    throw
}
