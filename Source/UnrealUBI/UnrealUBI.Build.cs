using UnrealBuildTool;

public class UnrealUBI : ModuleRules
{
    public UnrealUBI(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(
            new string[]
            {
                "Core",
                "CoreUObject",
                "Engine"
            });

        PrivateDependencyModuleNames.AddRange(
            new string[]
            {
                "UnrealEd",
                "AssetRegistry",
                "BlueprintGraph",
                "Kismet",
                "KismetCompiler",
                "Json",
                "JsonUtilities",
                "Slate",
                "SlateCore",
                "ToolMenus"
            });
    }
}