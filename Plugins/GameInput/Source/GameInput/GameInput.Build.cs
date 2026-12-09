// Copyright Epic Games, Inc. All Rights Reserved.

/**
 * @file GameInput.Build.cs
 * @brief GameInput 通用输入编排与纯策略工具模块构建规则定义
 */

using UnrealBuildTool;

public class GameInput : ModuleRules {
    public GameInput(ReadOnlyTargetRules Target) : base(Target) {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;

        PublicDependencyModuleNames.AddRange(new string[] {
            "Core",
            "CoreUObject",
            "Engine",
            "GameplayTags",
            "EnhancedInput",
            "InputCore",
            "DeveloperSettings",
            "GameCore",
        });

        PrivateDependencyModuleNames.AddRange(new string[] {
            "ApplicationCore",
            "GameLogging",
            "Slate",
            "SlateCore",
        });
    }
}
