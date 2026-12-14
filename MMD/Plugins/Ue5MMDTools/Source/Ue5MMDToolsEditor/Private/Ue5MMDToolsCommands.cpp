// Copyright Epic Games, Inc. All Rights Reserved.
#include "Ue5MMDToolsCommands.h"
#include "Ue5MMDTools.h"

#define LOCTEXT_NAMESPACE "FUe5MMDToolsModule"

void FUe5MMDToolsCommands::RegisterCommands()
{
	UI_COMMAND(OpenPluginWindow, "MMD Studio 制作工作台", "在当前关卡中编辑角色、材质、物理和序列", EUserInterfaceActionType::Button, FInputChord());
}

#undef LOCTEXT_NAMESPACE
