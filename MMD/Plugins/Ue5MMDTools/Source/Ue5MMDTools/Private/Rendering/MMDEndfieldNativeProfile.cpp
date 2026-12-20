#include "Rendering/MMDEndfieldNativeProfile.h"

#include "Components/MeshComponent.h"
#include "Engine/Texture.h"
#include "Engine/ToonProfile.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInterface.h"
#include "Rendering/MMDEndfieldNativeBackend.h"
#include "RenderUtils.h"
#include "Misc/SecureHash.h"
#include "Serialization/ObjectWriter.h"
#include "Stage/MMDStageRenderPreset.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#include "MMDEndfieldNativeRampData.inl"
#include "MMDEndfieldSkinLutData.inl"

static TAutoConsoleVariable<int32> CVarMMDLegacyLightPipelineAutoSleep(
    TEXT("r.MMD.LegacyLightPipeline.AutoSleep"),
    1,
    TEXT("0: 始终运行旧 LightDataRT/MMDShadowMapRT 管线；1: 当世界仅含原生 Substrate Toon (EndfieldV2/InfinityNikki) 角色且无旧 Unlit MMD 材质/舞台时休眠；2: 只要世界无旧 Unlit MMD 材质即休眠。"),
    ECVF_Default);

namespace MMDEndfieldNativeProfile
{
    namespace
    {
        constexpr uint32 mode2_recipe_version = 5;

        struct FSkinLightingMetadata
        {
            float values[9] = {MMDEndfieldSkinLutData::layout_version, 0.0f, 1.0f, 0.7f, 1.1f,
                0.6745f, 0.6116f, 0.5333f, 2.0f / 255.0f};
            float redness_values[6] = {0.0f, 0.22f, 0.035f, 1.0f, 0.4f, 0.30f};
        };

        FSkinLightingMetadata GetSkinLightingMetadata(const FMMDStageSkinLightingSettings* settings)
        {
            FSkinLightingMetadata metadata;
            if (!settings) return metadata;
            const auto finite_clamp = [](float value, float minimum, float maximum, float fallback)
            {
                return FMath::IsFinite(value) ? FMath::Clamp(value, minimum, maximum) : fallback;
            };
            metadata.values[1] = settings->bEnabled ? 1.0f : 0.0f;
            metadata.values[2] = finite_clamp(settings->ShadowLutStrength, 0.0f, 1.0f, 1.0f);
            metadata.values[3] = finite_clamp(settings->BodyViewScale, 0.0f, 2.0f, 0.7f);
            metadata.values[4] = finite_clamp(settings->FaceViewScale, 0.0f, 2.0f, 1.1f);
            metadata.values[5] = finite_clamp(settings->ViewTint.R, 0.0f, 2.0f, 0.6745f);
            metadata.values[6] = finite_clamp(settings->ViewTint.G, 0.0f, 2.0f, 0.6116f);
            metadata.values[7] = finite_clamp(settings->ViewTint.B, 0.0f, 2.0f, 0.5333f);
            metadata.values[8] = finite_clamp(settings->FaceAngularSoftness, 1.0f / 255.0f, 0.15f, 2.0f / 255.0f);
            metadata.redness_values[0] = finite_clamp(settings->RednessStrength, 0.0f, 1.0f, 0.0f);
            metadata.redness_values[1] = finite_clamp(settings->RednessWidth, 0.05f, 0.6f, 0.22f);
            metadata.redness_values[2] = finite_clamp(settings->RednessAngularWidth, 0.005f, 0.15f, 0.035f);
            metadata.redness_values[3] = finite_clamp(settings->RednessTint.R, 0.0f, 1.0f, 1.0f);
            metadata.redness_values[4] = finite_clamp(settings->RednessTint.G, 0.0f, 1.0f, 0.4f);
            metadata.redness_values[5] = finite_clamp(settings->RednessTint.B, 0.0f, 1.0f, 0.30f);
            return metadata;
        }

        FString BuildRoleCacheKey(EMMDMaterialRole role, const FMMDStageSkinLightingSettings* settings)
        {
            if (role != EMMDMaterialRole::Skin) return FString::FromInt(static_cast<int32>(role));
            const FSkinLightingMetadata metadata = GetSkinLightingMetadata(settings);
            FSHA1 hasher;
            hasher.Update(reinterpret_cast<const uint8*>(metadata.values), sizeof(metadata.values));
            hasher.Update(reinterpret_cast<const uint8*>(metadata.redness_values), sizeof(metadata.redness_values));
            // 同源的脸部/身体参数并存于缓存；不能修改另一份 MID 正在使用的瞬态 Profile。
            return FString::Printf(TEXT("%u:%s"), static_cast<uint32>(role), *hasher.Finalize().ToString());
        }

        struct FNativeProfileOptions
        {
            int32 mode = 2;
            float diffuse_scale = 1.0f;
            float specular_scale = 1.0f;
        };

        struct FOriginalRampState
        {
            FRuntimeCurveLinearColor diffuse_ramp;
            FRuntimeCurveLinearColor specular_ramp;
            TStrongObjectPtr<UCurveLinearColor> diffuse_external;
            TStrongObjectPtr<UCurveLinearColor> specular_external;
        };

        struct FClientRampSelection
        {
            const uint8 (*diffuse_pixels)[4] = nullptr;
            const float (*specular_tile)[3] = nullptr;
        };

        FClientRampSelection SelectClientRamps(EMMDMaterialRole role)
        {
            using namespace MMDEndfieldNativeRampData;
            switch (role)
            {
                // Body01 与 Face01 的完整 RD 像素相同；代表皮肤材质没有启用 RS。
                case EMMDMaterialRole::Skin: return {body_rd, nullptr};
                case EMMDMaterialRole::Hair: return {hair_rd, hair_rs_tile};
                case EMMDMaterialRole::Cloth: return {cloth_rd, cloth_rs_tile};
                default: return {};
            }
        }

        template <typename FSample>
        void WriteSampledCurve(FRichCurve& curve, const FSample& sample)
        {
            curve.Reset();
            curve.PreInfinityExtrap = RCCE_Constant;
            curve.PostInfinityExtrap = RCCE_Constant;
            curve.SetDefaultValue(sample(0));
            // 曲线键放在原纹理 texel 中心；atlas 的 64/256 分辨率均按同一 UV 重采样。
            for (int32 x = 0; x < MMDEndfieldNativeRampData::sample_count; ++x)
            {
                const float u = (static_cast<float>(x) + 0.5f) / MMDEndfieldNativeRampData::sample_count;
                curve.SetKeyInterpMode(curve.AddKey(u, sample(x)), RCIM_Linear);
            }
        }

        template <typename FSample>
        void WriteTiledCurve(FRichCurve& curve, const FSample& sample)
        {
            curve.Reset();
            curve.PreInfinityExtrap = RCCE_Constant;
            curve.PostInfinityExtrap = RCCE_Constant;
            curve.SetDefaultValue(sample(0));
            // RGB 是固定 256 槽数据包，不能让曲线在相邻数据槽之间插值。
            // atlas 按 texel 中心烘焙；宽度至少 256 时，shader 在 slot 中心选最近 texel Load。
            for (int32 slot = 0; slot < MMDEndfieldNativeRampData::rs_sample_count; ++slot)
            {
                const float u = static_cast<float>(slot) / MMDEndfieldNativeRampData::rs_sample_count;
                curve.SetKeyInterpMode(curve.AddKey(u, sample(slot)), RCIM_Constant);
            }
        }

        void ApplyClientRamps(UToonProfile* profile, const FClientRampSelection& selection, bool use_skin_cube,
            const FSkinLightingMetadata& skin_metadata)
        {
            if (!selection.diffuse_pixels) return;
            static_assert(MMDEndfieldSkinLutData::cube_sample_count <= MMDEndfieldNativeRampData::rs_sample_count);
            static_assert(MMDEndfieldSkinLutData::redness_tint_slot < MMDEndfieldNativeRampData::rs_sample_count);
            FLinearColor skin_cube[MMDEndfieldNativeRampData::rs_sample_count];
            if (use_skin_cube)
            {
                for (int32 slot = 0; slot < MMDEndfieldNativeRampData::rs_sample_count; ++slot)
                    skin_cube[slot] = MMDEndfieldSkinLutData::EvaluateSlot(slot);
                // 布局 42 仅借用两个尾槽；颜色立方体 0..215 和独立 RD.A 不变。
                skin_cube[MMDEndfieldSkinLutData::redness_parameters_slot] = FLinearColor(
                    skin_metadata.redness_values[0], skin_metadata.redness_values[1], skin_metadata.redness_values[2], 1.0f);
                skin_cube[MMDEndfieldSkinLutData::redness_tint_slot] = FLinearColor(
                    skin_metadata.redness_values[3], skin_metadata.redness_values[4], skin_metadata.redness_values[5], 1.0f);
            }
            auto& diffuse = profile->Settings.DiffuseRamp;
            auto& specular = profile->Settings.SpecularRamp;
            // RD 与 Hair/Cloth RS 保留线性数值；Skin RGB 改存原创配方，均绕开外部曲线的 HSV 调整。
            diffuse.ExternalCurve = nullptr;
            specular.ExternalCurve = nullptr;
            for (int32 channel = 0; channel < 3; ++channel)
            {
                WriteSampledCurve(diffuse.ColorCurves[channel], [&](int32 x)
                {
                    return static_cast<float>(selection.diffuse_pixels[x][channel]) / 255.0f;
                });
                WriteTiledCurve(specular.ColorCurves[channel], [&](int32 slot)
                {
                    if (use_skin_cube) return skin_cube[slot].Component(channel);
                    return selection.specular_tile ? selection.specular_tile[slot][channel] : 1.0f;
                });
            }
            // 原生 EvaluateToonProfileSpecularRamp 只读取 RGB；RD alpha 存放此处供插件按 diffuse u 读取。
            WriteSampledCurve(specular.ColorCurves[3], [&](int32 x)
            {
                return static_cast<float>(selection.diffuse_pixels[x][3]) / 255.0f;
            });
        }

        FNativeProfileOptions GetNativeProfileOptions()
        {
            const auto& backend = MMDEndfieldNativeBackend::GetStatus();
            FNativeProfileOptions options;
            options.mode = FMath::Clamp(backend.Mode, 0, 2);
            const IConsoleVariable* atlas_resolution = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Substrate.ToonProfile.Resolution"));
            // 低分辨率不能容纳 256 个独立 RGB 槽；整份副本退回原曲线与模式 0，禁止混用 tile。
            if (options.mode == 2 && (!atlas_resolution || atlas_resolution->GetInt() < MMDEndfieldNativeRampData::sample_count))
            {
                static bool warned_low_resolution = false;
                if (!warned_low_resolution)
                {
                    UE_LOG(LogTemp, Warning, TEXT("[EndfieldNative] Mode 2 requires r.Substrate.ToonProfile.Resolution >= 256; using original Toon curves and Mode 0. Set the resolution before applying the preset."));
                    warned_low_resolution = true;
                }
                options.mode = 0;
            }
            options.diffuse_scale = FMath::IsFinite(backend.IndirectDiffuseScale) ? FMath::Clamp(backend.IndirectDiffuseScale, 0.0f, 8.0f) : 1.0f;
            options.specular_scale = FMath::IsFinite(backend.IndirectSpecularScale) ? FMath::Clamp(backend.IndirectSpecularScale, 0.0f, 8.0f) : 1.0f;
            return options;
        }

        bool ComputeSourceSignature(UToonProfile* source, FSHAHash& signature)
        {
            // 对象引用本身只保存指针；关联曲线内容需分别纳入本进程缓存签名。
            UObject* objects[] = {
                source,
                source->Settings.DiffuseRamp.ExternalCurve.Get(),
                source->Settings.SpecularRamp.ExternalCurve.Get(),
                source->Settings.ShadowHatchingPatternDistributionRamp.ExternalCurve.Get(),
                source->Settings.SpecularIndirectRamp.ExternalCurve.Get()
            };
            FSHA1 hasher;
            for (UObject* object : objects)
            {
                TArray<uint8> bytes;
                if (IsValid(object))
                {
                    // 全量序列化，并跳过本地化命名空间初始化，避免读取签名时修改源资产。
                    FObjectWriter object_writer(object, bytes, true, true, false, PPF_DuplicateVerbatim);
                    if (object_writer.IsError()) return false;
                }
                const int32 byte_count = bytes.Num();
                hasher.Update(reinterpret_cast<const uint8*>(&byte_count), sizeof(byte_count));
                if (byte_count > 0) hasher.Update(bytes.GetData(), static_cast<uint64>(byte_count));
            }
            const FNativeProfileOptions options = GetNativeProfileOptions();
            hasher.Update(reinterpret_cast<const uint8*>(&options.mode), sizeof(options.mode));
            hasher.Update(reinterpret_cast<const uint8*>(&options.diffuse_scale), sizeof(options.diffuse_scale));
            hasher.Update(reinterpret_cast<const uint8*>(&options.specular_scale), sizeof(options.specular_scale));
            using namespace MMDEndfieldNativeRampData;
            hasher.Update(reinterpret_cast<const uint8*>(&mode2_recipe_version), sizeof(mode2_recipe_version));
            hasher.Update(reinterpret_cast<const uint8*>(&MMDEndfieldSkinLutData::recipe_version), sizeof(MMDEndfieldSkinLutData::recipe_version));
            hasher.Update(reinterpret_cast<const uint8*>(&MMDEndfieldSkinLutData::layout_version), sizeof(MMDEndfieldSkinLutData::layout_version));
            hasher.Update(reinterpret_cast<const uint8*>(&MMDEndfieldSkinLutData::cube_side), sizeof(MMDEndfieldSkinLutData::cube_side));
            hasher.Update(reinterpret_cast<const uint8*>(&MMDEndfieldSkinLutData::redness_parameters_slot), sizeof(MMDEndfieldSkinLutData::redness_parameters_slot));
            hasher.Update(reinterpret_cast<const uint8*>(&MMDEndfieldSkinLutData::redness_tint_slot), sizeof(MMDEndfieldSkinLutData::redness_tint_slot));
            hasher.Update(reinterpret_cast<const uint8*>(MMDEndfieldSkinLutData::shadow_transmission), sizeof(MMDEndfieldSkinLutData::shadow_transmission));
            hasher.Update(reinterpret_cast<const uint8*>(&algorithm_version), sizeof(algorithm_version));
            hasher.Update(reinterpret_cast<const uint8*>(&sample_count), sizeof(sample_count));
            hasher.Update(reinterpret_cast<const uint8*>(&rs_width), sizeof(rs_width));
            hasher.Update(reinterpret_cast<const uint8*>(&rs_height), sizeof(rs_height));
            hasher.Update(reinterpret_cast<const uint8*>(&rs_sample_count), sizeof(rs_sample_count));
            hasher.Update(reinterpret_cast<const uint8*>(body_rd), sizeof(body_rd));
            hasher.Update(reinterpret_cast<const uint8*>(hair_rd), sizeof(hair_rd));
            hasher.Update(reinterpret_cast<const uint8*>(cloth_rd), sizeof(cloth_rd));
            hasher.Update(reinterpret_cast<const uint8*>(cloth_rs_tile), sizeof(cloth_rs_tile));
            hasher.Update(reinterpret_cast<const uint8*>(hair_rs_tile), sizeof(hair_rs_tile));
            signature = hasher.Finalize();
            return true;
        }
    }

    bool IsInfinityNikkiParent(const UObject* material)
    {
        return IsValid(material) && material->GetPathName().StartsWith(TEXT("/Ue5MMDTools/Stages/Materials/InfinityNikki/"));
    }

    bool IsManagedParent(const UObject* material)
    {
        return IsInfinityNikkiParent(material) || (IsValid(material)
            && material->GetPathName().StartsWith(TEXT("/Ue5MMDTools/Stages/Materials/EndfieldV2/")));
    }

    bool IsManagedMaterial(const UMaterialInterface* material)
    {
        const UMaterialInterface* current = material;
        while (const UMaterialInstance* instance = Cast<UMaterialInstance>(current))
        {
            if (IsManagedParent(current)) return true;
            current = instance->Parent.Get();
        }
        // 工作台材质只使用原生 Toon，参与旧灯光休眠，不加入风格专属的载荷绑定。
        return IsManagedParent(current) || (IsValid(current)
            && current->GetPathName().StartsWith(TEXT("/Ue5MMDTools/Resources/StudioToon/M_MMD_Studio_")));
    }

    bool IsLegacyMMDMaterial(const UMaterialInterface* material)
    {
        if (!IsValid(material) || IsManagedMaterial(material)) return false;
        const UMaterialInterface* current = material;
        while (IsValid(current))
        {
            const FString path = current->GetPathName();
            const FString name = current->GetName();
            if (path.StartsWith(TEXT("/Ue5MMDTools/Rendering/M_MMD_EndfieldOutline"))
                || path.StartsWith(TEXT("/Ue5MMDTools/Materials/M_MMD_Outline"))
                || path.StartsWith(TEXT("/Ue5MMDTools/Materials/M_MMD_Skybox")))
            {
                return false;
            }
            if (path.StartsWith(TEXT("/Ue5MMDTools/"))
                || name.StartsWith(TEXT("M_TMMD_"))
                || name.StartsWith(TEXT("MI_TMMD_"))
                || name.StartsWith(TEXT("M_MMD_"))
                || name.StartsWith(TEXT("MMDBaseToon")))
            {
                return true;
            }
            const UMaterialInstance* instance = Cast<UMaterialInstance>(current);
            current = instance ? instance->Parent.Get() : nullptr;
        }
        UTexture* dummy = nullptr;
        return material->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("light_data_tex")), dummy)
            || material->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("mmd_shadow_map")), dummy);
    }

    bool DoesWorldRequireLegacyLightPipeline(UWorld* world)
    {
        if (!IsValid(world)) return true;
        const int32 sleep_mode = CVarMMDLegacyLightPipelineAutoSleep.GetValueOnGameThread();
        if (sleep_mode <= 0) return true;
        if (!Substrate::IsToonProfileEnabled()) return true;

        bool has_native_toon = false;
        for (TActorIterator<AActor> it(world); it; ++it)
        {
            AActor* actor = *it;
            if (!IsValid(actor) || actor->IsHidden()) continue;
            TInlineComponentArray<UMeshComponent*> components(actor);
            for (UMeshComponent* component : components)
            {
                if (!IsValid(component) || !component->IsRegistered() || !component->IsVisible()) continue;
                const int32 count = component->GetNumMaterials();
                for (int32 index = 0; index < count; ++index)
                {
                    const UMaterialInterface* material = component->GetMaterial(index);
                    if (!IsValid(material)) continue;
                    if (IsManagedMaterial(material))
                    {
                        has_native_toon = true;
                    }
                    else if (IsLegacyMMDMaterial(material))
                    {
                        return true;
                    }
                }
            }
        }
        if (sleep_mode >= 2) return false;
        return !has_native_toon;
    }

    bool MarkTransient(UToonProfile* profile, EMMDMaterialRole role, bool apply_client_ramps,
        const FMMDStageSkinLightingSettings* skin_settings, bool infinity_nikki)
    {
        if (!IsValid(profile) || !profile->HasAnyFlags(RF_Transient) || static_cast<uint8>(role) > 5) return false;
        check(IsInGameThread());
        // 弱引用包含 UObject 序列号，地址复用不会误用旧快照；外部源曲线由强引用保护。
        static TMap<TWeakObjectPtr<UToonProfile>, FOriginalRampState> original_ramps;
        for (auto iterator = original_ramps.CreateIterator(); iterator; ++iterator)
        {
            if (!iterator.Key().IsValid()) iterator.RemoveCurrent();
        }
        FOriginalRampState* original = original_ramps.Find(profile);
        if (!original)
        {
            original = &original_ramps.FindOrAdd(profile);
            original->diffuse_ramp = profile->Settings.DiffuseRamp;
            original->specular_ramp = profile->Settings.SpecularRamp;
            original->diffuse_external = TStrongObjectPtr<UCurveLinearColor>(original->diffuse_ramp.ExternalCurve.Get());
            original->specular_external = TStrongObjectPtr<UCurveLinearColor>(original->specular_ramp.ExternalCurve.Get());
        }
        // 先还原两个 ramp，支持同一瞬态副本跨角色、模式 0/1/2 重用。
        profile->Settings.DiffuseRamp = original->diffuse_ramp;
        profile->Settings.SpecularRamp = original->specular_ramp;
        const FNativeProfileOptions options = GetNativeProfileOptions();
        const bool use_skin_cube = !infinity_nikki && apply_client_ramps && options.mode == 2 && role == EMMDMaterialRole::Skin;
        const FSkinLightingMetadata skin_metadata = GetSkinLightingMetadata(role == EMMDMaterialRole::Skin ? skin_settings : nullptr);
        if (!infinity_nikki && apply_client_ramps && options.mode == 2) ApplyClientRamps(profile, SelectClientRamps(role), use_skin_cube, skin_metadata);
        FRichCurve* alpha_curve = &profile->Settings.DiffuseRamp.ColorCurves[3];
        if (UCurveLinearColor* source_curve = profile->Settings.DiffuseRamp.ExternalCurve)
        {
            UCurveLinearColor* curve = DuplicateObject<UCurveLinearColor>(source_curve, GetTransientPackage());
            if (!curve) return false;
            curve->SetFlags(RF_Transient);
            curve->ClearFlags(RF_Public | RF_Standalone);
            curve->AdjustMinAlpha = 0.0f;
            curve->AdjustMaxAlpha = 1.0f;
            profile->Settings.DiffuseRamp.ExternalCurve = curve;
            alpha_curve = &curve->FloatCurves[3];
        }
        FRichCurve& alpha = *alpha_curve;
        alpha.Reset();
        const float first = -32.0f - static_cast<float>(role);
        const float last = -64.0f - static_cast<float>(role);
        // metadata 的键位置和值约定保持不变，客户端 RD alpha 不占用这些位置。
        for (const TPair<float, float>& key : {
            TPair<float, float>(0.0f, first), {0.125f, first},
            {0.1875f, static_cast<float>(options.mode)}, {0.3125f, static_cast<float>(options.mode)},
            {0.375f, options.diffuse_scale}, {0.4375f, options.diffuse_scale},
            {0.5f, options.specular_scale}, {0.625f, options.specular_scale},
            {0.875f, last}, {1.0f, last}
        })
        {
            alpha.SetKeyInterpMode(alpha.AddKey(key.Key, key.Value), RCIM_Linear);
        }
        if (use_skin_cube)
        {
            constexpr int32 metadata_centers[] = {9, 10, 11, 21, 22, 23, 29, 30, 31};
            // 只用既有字段间的空隙；mode/GI/signature 与整段 diagnostic 平台不变。
            for (int32 index = 0; index < UE_ARRAY_COUNT(metadata_centers); ++index)
            {
                const float center = static_cast<float>(metadata_centers[index]) / 64.0f;
                alpha.SetKeyInterpMode(alpha.AddKey(center - 1.0f / 256.0f, skin_metadata.values[index]), RCIM_Linear);
                alpha.SetKeyInterpMode(alpha.AddKey(center + 1.0f / 256.0f, skin_metadata.values[index]), RCIM_Linear);
            }
        }
        if (infinity_nikki)
        {
            // 位于镜面 GI 与诊断平台之间，正值24不会与旧配方的插值值混淆。
            for (float position : {0.65625f, 0.6875f, 0.71875f})
                alpha.SetKeyInterpMode(alpha.AddKey(position, 24.0f), RCIM_Linear);
        }
        return true;
    }

    UToonProfile* GetOrCreate(UToonProfile* source, EMMDMaterialRole role,
        const FMMDStageSkinLightingSettings* skin_settings, bool infinity_nikki)
    {
        if (!IsValid(source) || static_cast<uint8>(role) > 5) return source;
        check(IsInGameThread());
        using FRoleCache = TMap<FString, TWeakObjectPtr<UToonProfile>>;
        struct FSourceCacheEntry
        {
            FSHAHash source_signature{};
            FRoleCache roles;
        };
        static TMap<TWeakObjectPtr<UToonProfile>, FSourceCacheEntry> cache;
        for (auto iterator = cache.CreateIterator(); iterator; ++iterator)
        {
            if (!iterator.Key().IsValid()) iterator.RemoveCurrent();
        }
        FSHAHash source_signature;
        if (!ComputeSourceSignature(source, source_signature)) return source;
        FSourceCacheEntry& source_entry = cache.FindOrAdd(source);
        if (source_entry.source_signature != source_signature)
        {
            // 源曲线或后端参数变化后按角色重建，旧副本由原 MID 持有至替换。
            source_entry.roles.Reset();
            source_entry.source_signature = source_signature;
        }
        FRoleCache& roles = source_entry.roles;
        for (auto iterator = roles.CreateIterator(); iterator; ++iterator)
        {
            if (!iterator.Value().IsValid()) iterator.RemoveCurrent();
        }
        const FString role_key = BuildRoleCacheKey(role, skin_settings) + (infinity_nikki ? TEXT(":nikki1") : TEXT(""));
        if (const TWeakObjectPtr<UToonProfile>* existing = roles.Find(role_key))
        {
            if (existing->IsValid()) return existing->Get();
        }
        UToonProfile* profile = DuplicateObject<UToonProfile>(source, GetTransientPackage());
        if (!profile) return source;
        profile->SetFlags(RF_Transient);
        profile->ClearFlags(RF_Public | RF_Standalone);
        profile->Guid = FGuid::NewGuid();
        if (!MarkTransient(profile, role, true, skin_settings, infinity_nikki)) return source;
        roles.Add(role_key, profile);
        // MID 的 ToonProfileOverride 强引用负责副本生命周期，缓存只持弱引用。
        return profile;
    }
}
