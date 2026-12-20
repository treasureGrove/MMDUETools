#pragma once

#include "Commandlets/Commandlet.h"
#include "MMDStudioToonCommandlet.generated.h"

/** 校验工作台材质库。仅传入 -Generate 时写入生成器管理的资产。 */
UCLASS()
class UMMDStudioToonCommandlet : public UCommandlet
{
	GENERATED_BODY()
public:
	UMMDStudioToonCommandlet();
	virtual int32 Main(const FString& Params) override;
};
