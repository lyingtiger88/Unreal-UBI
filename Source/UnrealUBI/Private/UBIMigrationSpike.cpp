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
#include "HAL/PlatformFileManager.h"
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

        // Accept assets from the project mount (/Game/) and mounted plugin
        // content roots. Engine (/Engine/) and native script (/Script/) packages
        // are requirements, not migratable content roots.
        auto GetMountRoot = [](const FString& PackagePath) -> FString
        {
            if (!PackagePath.StartsWith(TEXT("/")))
            {
                return FString();
            }

            const int32 SecondSlash = PackagePath.Find(
                TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromStart, 1);
            if (SecondSlash == INDEX_NONE)
            {
                return FString();
            }

            return PackagePath.Left(SecondSlash + 1);
        };

        TArray<FName> RootPackages;
        TSet<FName> RootSet;
        TSet<FString> RootMounts;
        for (const FAssetData& Asset : SelectedAssets)
        {
            if (Asset.PackageName.IsNone())
            {
                continue;
            }

            const FString PackagePath = Asset.PackageName.ToString();
            const FString MountRoot = GetMountRoot(PackagePath);
            const bool bSupportedContentRoot =
                !MountRoot.IsEmpty() &&
                MountRoot != TEXT("/Engine/") &&
                MountRoot != TEXT("/Script/") &&
                !PackagePath.StartsWith(TEXT("/Engine/")) &&
                !PackagePath.StartsWith(TEXT("/Script/"));

            if (!bSupportedContentRoot)
            {
                UE_LOG(LogUBIMigrationSpike, Warning,
                    TEXT("Skipping unsupported root package: %s"),
                    *PackagePath);
                continue;
            }

            if (!RootSet.Contains(Asset.PackageName))
            {
                RootSet.Add(Asset.PackageName);
                RootPackages.Add(Asset.PackageName);
                RootMounts.Add(MountRoot);
            }
        }

        if (RootPackages.IsEmpty())
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("No supported content roots selected. Select /Game or mounted plugin Content assets; /Engine and /Script roots are requirements only."));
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

                const FString DependencyPath = Dependency.ToString();
                const FString DependencyMount = GetMountRoot(DependencyPath);
                const bool bIsPackageableContent =
                    DependencyPath.StartsWith(TEXT("/Game/")) || RootMounts.Contains(DependencyMount);

                if (bIsPackageableContent)
                {
                    Visited.Add(Dependency);
                    Queue.Add(Dependency);
                    AllDependenciesToMigrate.Add(Dependency);
                }
                else
                {
                    // Record external mounts as requirements, but do not recursively
                    // scan their entire dependency graphs. Doing so can pull huge,
                    // unrelated Engine/plugin graphs into this root's scan.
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
        const FString StagingRoot = FPaths::Combine(
            FPaths::ProjectSavedDir(), TEXT("UBI"), TEXT("Staging"), RunId);
        const FString StagingContent = FPaths::Combine(StagingRoot, TEXT("Content"));
        const FString StagingConfig = FPaths::Combine(StagingRoot, TEXT("Config"));

        // AssetTools validates the destination as an actual game Content folder.
        // A bare Saved/.../Content directory is rejected even though its leaf is
        // named "Content". Give the isolated staging directory the minimum
        // project structure required by the migration API: .uproject + Config + Content.
        const FString SourceProjectFile = FPaths::GetProjectFilePath();
        const FString SourceConfig = FPaths::ProjectConfigDir();
        const FString StagingProjectFile = FPaths::Combine(
            StagingRoot, FPaths::GetCleanFilename(SourceProjectFile));

        IFileManager::Get().MakeDirectory(*StagingRoot, true);
        IFileManager::Get().MakeDirectory(*StagingContent, true);

        if (!IFileManager::Get().FileExists(*SourceProjectFile) ||
            !IFileManager::Get().DirectoryExists(*SourceConfig))
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("Cannot prepare isolated staging project. Project file: %s; Config: %s"),
                *SourceProjectFile, *SourceConfig);
            return;
        }

        if (IFileManager::Get().Copy(*StagingProjectFile, *SourceProjectFile) != COPY_OK)
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("Failed to copy project descriptor into staging: %s"), *StagingProjectFile);
            return;
        }

        IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
        if (!PlatformFile.CopyDirectoryTree(*StagingConfig, *SourceConfig, true))
        {
            UE_LOG(LogUBIMigrationSpike, Error,
                TEXT("Failed to copy project Config directory into staging: %s"), *StagingConfig);
            return;
        }

        FAssetToolsModule& AssetToolsModule =
            FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools"));
        IAssetTools& AssetTools = AssetToolsModule.Get();

        FMigrationOptions MigrationOptions;
        MigrationOptions.bPrompt = false;
        MigrationOptions.bIgnoreDependencies = false;
        MigrationOptions.AssetConflict = EAssetMigrationConflict::Cancel;

        UE_LOG(LogUBIMigrationSpike, Display,
            TEXT("Starting migration spike: %d roots, %d packageable dependencies, %d external requirements. Destination: %s"),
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
        for (const FName& Dependency : AllDependenciesToMigrate)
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
