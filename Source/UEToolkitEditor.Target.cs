// Copyright Epic Games, Inc. All Rights Reserved.

using System;
using UnrealBuildTool;
using System.Collections.Generic;

public class UEToolkitEditorTarget : TargetRules
{
	public UEToolkitEditorTarget( TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("UEToolkit");

		if (string.Equals(Environment.GetEnvironmentVariable("UE_ENABLE_COVERAGE"), "1", StringComparison.Ordinal))
		{
			bOverrideBuildEnvironment = true;
			if (Target.Platform == UnrealTargetPlatform.Mac)
			{
				AdditionalCompilerArguments = "-fprofile-instr-generate -fcoverage-mapping";
				AdditionalLinkerArguments = "-fprofile-instr-generate";
			}
			else
			{
				bCodeCoverage = true;
			}
		}
	}
}
