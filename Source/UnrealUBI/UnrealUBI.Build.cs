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
                "AssetTools",
                "ContentBrowser",
                "AssetRegistry",
                "BlueprintGraph",
                "Kismet",
                "KismetCompiler",
                "Json",
                "JsonUtilities",
                "ApplicationCore",
                "Slate",
                "SlateCore",
                "ToolMenus",
                "DesktopPlatform"
            });
    }
}