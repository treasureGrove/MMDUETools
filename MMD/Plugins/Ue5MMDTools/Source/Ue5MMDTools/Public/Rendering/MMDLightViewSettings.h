#pragma once

#include "SceneView.h"

// 仅在当前视图族内传递编辑器预览设置，避免覆盖全局阴影质量或误用另一视口的结果。
struct UE5MMDTOOLS_API FMMDLightViewSettings final : public ISceneViewFamilyExtentionData
{
	static const TCHAR GSubclassIdentifier[];
	virtual const TCHAR* GetSubclassIdentifier() const override { return GSubclassIdentifier; }
	bool bLightweight = false;
};
