#include "UBIMigrationSpike.h"
#include "Modules/ModuleManager.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetData.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserSingleton.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogUBIMigrationSpike, Log, All);

namespace UnrealUBI
{
    void RunMigrationSpike()
    {
        FContentBrowserModule& ContentBrowserModule =
            FModuleManager::LoadModuleChecked<FContentBrowserModule>(TEXT("ContentBrowser"));
        TArray<FAssetData> SelectedAssets;
        ContentBrowserModule.Get().GetSelectedAssets(SelectedAssets);

        if (SelectedAssets.IsEmpty())
        {
            UE_LOG(LogUBIMigrationSpike, Warning,
                TEXT("Select one or more assets in the Content Browser before running UBI.MigrateSelection."));
            return;
        }

        TArray<FName> RootPackages;
        TSet<FName> RootSet;
        for (const FAssetData& Asset : SelectedAssets)
        {
            if (Asset.PackageName.IsNone())
            {
                continue;
            }

            // This first spike intentionally migrates project assets only.
            // Engine and plugin assets are recorded as requirements, not copied.
            if (!Asset.PackageName.ToString().StartsWith(TEXT("/Game/")))
            {
                UE_LOG(LogUBIMigrationSpike, Warning,
                    TEXT("Skipping non-project root asset for this spike: %s"),
                    *Asset.PackageName.ToString());
                continue;
            }

            if (!RootSet.Contains(Asset.PackageName))
            {
                RootSet.Add(Asset.PackageName);
                RootPackages.Add(Asset.PackageName);
            }
        }

        if (RootPackages.IsEmpty())
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("No /Game root assets selected. Engine/plugin roots are not supported by this first spike."));
            return;
        }

        FAssetRegistryModule& AssetRegistryModule =
            FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
        IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

        FAssetRegistryDependencyOptions DependencyOptions;
        DependencyOptions.bIncludeHardPackageReferences = true;
        DependencyOptions.bIncludeSoftPackageReferences = true;
        DependencyOptions.bIncludeHardManagementReferences = true;
        DependencyOptions.bIncludeSoftManagementReferences = true;
        DependencyOptions.bIncludeGamePackageReferences = true;
        DependencyOptions.bIncludeEditorOnlyPackageReferences = true;

        TArray<FName> Queue = RootPackages;
        TSet<FName> Visited = RootSet;
        TSet<FName> AllDependenciesToMigrate;
        TSet<FName> ExcludedDependencies;
        int32 QueueIndex = 0;
        bool bSafetyLimitReached = false;
        const int32 MaxPackages = 10000;

        while (QueueIndex < Queue.Num())
        {
            const FName CurrentPackage = Queue[QueueIndex++];
            TArray<FName> Dependencies;
            AssetRegistry.K2_GetDependencies(CurrentPackage, DependencyOptions, Dependencies);

            for (const FName& Dependency : Dependencies)
            {
                if (Dependency.IsNone() || Visited.Contains(Dependency))
                {
                    continue;
                }

                if (Visited.Num() >= MaxPackages)
                {
                    bSafetyLimitReached = true;
                    break;
                }

                Visited.Add(Dependency);
                Queue.Add(Dependency);

                const FString DependencyPath = Dependency.ToString();
                if (DependencyPath.StartsWith(TEXT("/Game/")))
                {
                    AllDependenciesToMigrate.Add(Dependency);
                }
                else
                {
                    // Engine, script and plugin packages remain external requirements.
                    ExcludedDependencies.Add(Dependency);
                }
            }

            if (bSafetyLimitReached)
            {
                break;
            }
        }

        if (bSafetyLimitReached)
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("Dependency scan exceeded the %d-package safety limit. Migration was cancelled."),
                MaxPackages);
            return;
        }

        const FString RunId = FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S"));
        const FString StagingContent = FPaths::Combine(
            FPaths::ProjectSavedDir(), TEXT("UBI"), TEXT("Staging"), RunId, TEXT("Content"));
        IFileManager::Get().MakeDirectory(*StagingContent, true);

        FAssetToolsModule& AssetToolsModule =
            FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
        IAssetTools& AssetTools = AssetToolsModule.Get();

        FMigrationOptions MigrationOptions;
        MigrationOptions.bPrompt = false;
        MigrationOptions.bIgnoreDependencies = false;
        MigrationOptions.AssetConflict = EAssetMigrationConflict::Cancel;

        UE_LOG(LogUBIMigrationSpike, Display,
            TEXT("Starting migration spike: %d roots, %d project dependencies, %d external requirements. Destination: %s"),
            RootPackages.Num(), AllDependenciesToMigrate.Num(), ExcludedDependencies.Num(), *StagingContent);

        AssetTools.MigratePackages(
            RootPackages,
            StagingContent,
            AllDependenciesToMigrate,
            ExcludedDependencies,
            MigrationOptions);

        TArray<FString> MigratedFiles;
        IFileManager::Get().FindFilesRecursive(
            MigratedFiles, *StagingContent, TEXT("*"), true, false, false);

        MigratedFiles.Sort();

        FString Report;
        Report += TEXT("Unreal UBI - UE 5.8 Migration Spike\n");
        Report += TEXT("=====================================\n");
        Report += FString::Printf(TEXT("Project: %s\n"), FApp::GetProjectName());
        Report += FString::Printf(TEXT("Run: %s\n"), *RunId);
        Report += FString::Printf(TEXT("StagingContent: %s\n"), *StagingContent);
        Report += FString::Printf(TEXT("RootAssets: %d\n"), RootPackages.Num());
        Report += FString::Printf(TEXT("ProjectDependencies: %d\n"), AllDependenciesToMigrate.Num());
        Report += FString::Printf(TEXT("ExternalRequirements: %d\n"), ExcludedDependencies.Num());
        Report += FString::Printf(TEXT("StagedFiles: %d\n"), MigratedFiles.Num());
        Report += TEXT("SHA256: PENDING_IMPLEMENTATION\n");
        Report += TEXT("\n[ROOT PACKAGES]\n");
        for (const FName& Root : RootPackages)
        {
            Report += Root.ToString() + TEXT("\n");
        }
        Report += TEXT("\n[PROJECT DEPENDENCIES]\n");
        TArray<FName> SortedProjectDependencies = AllDependenciesToMigrate.Array();
        SortedProjectDependencies.Sort(FNameLexicalLess());
        for (const FName& Dependency : SortedProjectDependencies)
        {
            Report += Dependency.ToString() + TEXT("\n");
        }
        Report += TEXT("\n[EXTERNAL REQUIREMENTS]\n");
        for (const FName& Requirement : ExcludedDependencies)
        {
            Report += Requirement.ToString() + TEXT("\n");
        }
        Report += TEXT("\n[STAGED FILES]\n");
        for (const FString& FilePath : MigratedFiles)
        {
            const int64 FileSize = IFileManager::Get().FileSize(*FilePath);
            Report += FString::Printf(TEXT("%s\t%lld bytes\n"), *FilePath, FileSize);
        }

        const FString ReportDirectory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UBI"), TEXT("Reports"));
        IFileManager::Get().MakeDirectory(*ReportDirectory, true);
        const FString ReportPath = FPaths::Combine(ReportDirectory, FString::Printf(
            TEXT("MigrationSpike-%s.txt"), *RunId));

        if (!FFileHelper::SaveStringToFile(
            Report, *ReportPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("Migration completed but report could not be saved: %s"), *ReportPath);
            return;
        }

        UE_LOG(LogUBIMigrationSpike, Display,
            TEXT("Migration spike returned. Staged files: %d. Report: %s"),
            MigratedFiles.Num(), *ReportPath);

        if (MigratedFiles.IsEmpty())
        {
            UE_LOG(LogUBIMigrationSpike, Warning,
                TEXT("No files were found in staging. Treat this run as unsuccessful until the AssetTools output is inspected."));
        }
    }
}
