#include "MMDStudioToonLibrary.h"
#include "Materials/MaterialInterface.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Stage/MMDStageLibrary.h"

namespace MMDStudioMaterials::Toon
{
TConstArrayView<FRecipe> Recipes()
{
	// 色卡只用于材质球。应用到角色时，明暗分段与高光由原生 Toon 按灯计算，保留 PMX 底色。
	using G = EMaterialGroup;
	static const FRecipe Library[] =
	{
		// 阴影色倍率、明暗交界、过渡宽度、中间调宽度 / 粗糙、高光、金属、各向异性 / 高光阈值和增益 / 饱和度与边缘 / 间接光
		{ TEXT("Cel"), TEXT("二阶赛璐璐"), G::Toon, {109,163,220}, {.34f,.39f,.53f}, .55f,.012f,0,
			.54f,.32f,0,0, .60f,2.5f, 1.10f,.14f,.07f, {.80f,.94f,1}, .52f,.32f },
		{ TEXT("Indigo"), TEXT("靛蓝三阶"), G::Toon, {124,126,210}, {.19f,.21f,.40f}, .64f,.012f,.23f,
			.45f,.40f,0,0, .52f,4, 1.12f,.2f,.22f, {.42f,.74f,1}, .43f,.46f },
		{ TEXT("Gouache"), TEXT("水彩漫反射"), G::Toon, {232,167,153}, {.57f,.46f,.53f}, .52f,.24f,0,
			.84f,.22f,0,0, .58f,.9f, .84f,.38f,.08f, {1,.82f,.72f}, .75f,.22f },
		{ TEXT("Peach"), TEXT("蜜桃肌"), G::Face, {249,192,169}, {.80f,.60f,.56f}, .41f,.17f,0,
			.69f,.18f,0,0, .62f,.82f, 1.02f,.26f,.06f, {1,.68f,.52f}, .59f,.18f },
		{ TEXT("Porcelain"), TEXT("冷瓷肌"), G::Face, {241,210,207}, {.65f,.58f,.69f}, .46f,.20f,0,
			.59f,.24f,0,0, .66f,1.4f, .92f,.18f,.09f, {1,.85f,.82f}, .63f,.27f },
		{ TEXT("InkHair"), TEXT("墨色发束"), G::Hair, {77,85,122}, {.18f,.22f,.35f}, .60f,.018f,.18f,
			.43f,.46f,0,.72f, .35f,3.8f, 1.12f,.16f,.15f, {.58f,.78f,1}, .46f,.42f },
		{ TEXT("SilkHair"), TEXT("绢光发丝"), G::Hair, {115,190,197}, {.37f,.37f,.54f}, .58f,.065f,.22f,
			.35f,.60f,0,.82f, .25f,5, 1.02f,.24f,.26f, {.78f,.93f,1}, .56f,.59f },
		{ TEXT("Cotton"), TEXT("哑光棉布"), G::Cloth, {133,168,151}, {.40f,.41f,.48f}, .58f,.095f,0,
			.89f,.12f,0,0, .76f,.8f, .93f,.30f,.04f, {1,.93f,.88f}, .64f,.20f },
		{ TEXT("Velvet"), TEXT("天鹅绒"), G::Cloth, {147,53,107}, {.23f,.17f,.27f}, .60f,.16f,0,
			.75f,.24f,0,0, .60f,1, 1.12f,.53f,.46f, {1,.67f,.81f}, .45f,.26f },
		{ TEXT("Satin"), TEXT("丝缎"), G::Cloth, {162,140,205}, {.37f,.33f,.52f}, .61f,.07f,.19f,
			.36f,.68f,.06f,-.62f, .26f,3.6f, 1,.31f,.18f, {1,.85f,.98f}, .52f,.72f },
		{ TEXT("Silver"), TEXT("冷调银"), G::Metal, {196,207,225}, {.18f,.23f,.32f}, .63f,.02f,.26f,
			.23f,.57f,.72f,0, .19f,.88f, .72f,.14f,.36f, {.62f,.83f,1}, .42f,1 },
		{ TEXT("Champagne"), TEXT("香槟金"), G::Metal, {233,180,99}, {.38f,.24f,.11f}, .60f,.022f,.22f,
			.29f,.58f,.60f,.24f, .26f,1.1f, 1.22f,.21f,.44f, {1,.74f,.34f}, .45f,.94f },
		{ TEXT("Lacquer"), TEXT("亮漆"), G::Metal, {130,41,53}, {.20f,.22f,.32f}, .54f,.06f,0,
			.20f,.67f,.12f,0, .28f,3.4f, 1.15f,.13f,.20f, {1,.93f,.93f}, .42f,.95f },
		{ TEXT("Pearl"), TEXT("珍珠柔光"), G::Metal, {216,190,217}, {.48f,.42f,.59f}, .55f,.21f,0,
			.42f,.55f,.18f,0, .35f,2.6f, .87f,.44f,.47f, {.50f,.93f,1}, .66f,.82f },
		{ TEXT("Gem"), TEXT("晶石"), G::Metal, {68,161,195}, {.14f,.23f,.44f}, .67f,.025f,.32f,
			.21f,.82f,.24f,0, .18f,2.9f, 1.25f,.28f,.56f, {.59f,.94f,1}, .50f,.84f },
		{ TEXT("Iris"), TEXT("玻璃瞳"), G::Eye, {95,152,199}, {.50f,.55f,.70f}, .53f,.06f,0,
			.26f,.71f,0,0, .47f,6, 1.10f,.16f,.08f, {.76f,.91f,1}, .56f,.60f }
	};
	return MakeArrayView(Library);
}

TConstArrayView<FStyle> Styles()
{
	// 顺序与 EMMDMaterialRole 的通用、皮肤、毛发、布料、金属、眼睛一致。
	static const FStyle Presets[] =
	{
		{ TEXT("cel"), TEXT("赛璐璐"), TEXT("二阶明暗、蜜桃肌、绢光发丝、棉布与冷银。"),
			{ TEXT("Cel"), TEXT("Peach"), TEXT("SilkHair"), TEXT("Cotton"), TEXT("Silver"), TEXT("Iris") } },
		{ TEXT("pastel"), TEXT("柔彩"), TEXT("柔和色阶、冷瓷肌、绢光发丝、丝缎与珍珠。"),
			{ TEXT("Gouache"), TEXT("Porcelain"), TEXT("SilkHair"), TEXT("Satin"), TEXT("Pearl"), TEXT("Iris") } },
		{ TEXT("nocturne"), TEXT("夜曲"), TEXT("靛蓝三阶、冷瓷肌、墨色发束、天鹅绒与金饰。"),
			{ TEXT("Indigo"), TEXT("Porcelain"), TEXT("InkHair"), TEXT("Velvet"), TEXT("Champagne"), TEXT("Iris") } }
	};
	return MakeArrayView(Presets);
}

EMMDMaterialRole ResolveRole(USkeletalMeshComponent* Component, int32 Slot)
{
	const auto Role = UMMDStageLibrary::GetResolvedCharacterMaterialRole(Component, Slot);
	if (Role != EMMDMaterialRole::Generic || UMMDStageLibrary::GetResolvedCharacterMaterialRoleReason(Component, Slot) != TEXT("generic:unrecognized")) return Role;
	// 只补齐常见 PMX 部位名，保留手动指定的通用槽、睫毛和附脸层。
	const auto& M = Component->GetSkeletalMeshAsset()->GetMaterials()[Slot];
	FString Words = FName::NameToDisplayString(M.MaterialSlotName.ToString(), false).ToLower();
	for (auto& Ch : Words) if (!FChar::IsAlpha(Ch)) Ch = ' ';
	Words = TEXT(" ") + Words + TEXT(" ");
	if (Words.Contains(TEXT(" pupils "))) return EMMDMaterialRole::Eye;
	for (const TCHAR* Part : {TEXT(" dress "),TEXT(" stocking "),TEXT(" stockings "),TEXT(" glove "),TEXT(" frill "),
		TEXT(" blouse "),TEXT(" choker "),TEXT(" belt "),TEXT(" leggings "),TEXT(" 蕾丝 "),TEXT("蕾絲"),TEXT("レース")})
		if (Words.Contains(Part)) return EMMDMaterialRole::Cloth;
	if (Words.TrimStartAndEnd() == TEXT("body")) return EMMDMaterialRole::Skin;
	return Role;
}

const FRecipe* ForRole(const FStyle& Style, int32 Role)
{
	const TCHAR* Name = Style.Roles[Role >= 0 && Role < UE_ARRAY_COUNT(Style.Roles) ? Role : 0];
	return Recipes().FindByPredicate([Name](const FRecipe& R){ return !FCString::Strcmp(R.Id, Name); });
}

static const TCHAR* Suffix(EBlendMode Blend)
{
	return Blend == BLEND_Opaque ? TEXT("Opaque") : Blend == BLEND_Masked ? TEXT("Masked") : TEXT("Translucent");
}

FString MasterName(EBlendMode Blend)
{
	return FString(TEXT("M_MMD_Studio_")) + Suffix(Blend);
}

FString InstancePath(const FRecipe& Recipe, EBlendMode Blend)
{
	const FString Name = FString::Printf(TEXT("MI_Studio_%s_%s"), Recipe.Id, Suffix(Blend));
	return FString(Root) + Name + TEXT(".") + Name;
}

const FRecipe* Find(const FString& ObjectPath)
{
	if (!ObjectPath.StartsWith(Root)) return nullptr;
	for (const auto& Recipe : Recipes())
		if (ObjectPath == InstancePath(Recipe, BLEND_Opaque)) return &Recipe;
	return nullptr;
}

UMaterialInterface* MatchBlend(UMaterialInterface* Parent, UMaterialInterface* Source)
{
	if (!Source || !Parent || Source->GetBlendMode() == BLEND_Opaque) return Parent;
	const FRecipe* Recipe = Find(Parent->GetPathName());
	return Recipe ? LoadObject<UMaterialInterface>(nullptr, *InstancePath(*Recipe, Source->GetBlendMode())) : Parent;
}
}
