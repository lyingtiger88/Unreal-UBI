#include "Modules/ModuleManager.h"
#include "UBIMigrationSpike.h"
#include "BlueprintEditorContext.h"
#include "ToolMenus.h"
#include "ToolMenu.h"
#include "ToolMenuSection.h"
#include "ToolMenuEntry.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformApplicationMisc.h"
#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "Widgets/SWindow.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Input/SMultiLineEditableTextBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"
#include "Styling/AppStyle.h"
#include "HAL/IConsoleManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "AssetRegistry/AssetData.h"
#include "Engine/Blueprint.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphUtilities.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/EngineVersion.h"
#include "Misc/App.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Dom/JsonObject.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/Package.h"

DEFINE_LOG_CATEGORY_STATIC(LogUnrealUBI, Log, All);

namespace UnrealUBI
{
    static TSharedRef<FJsonObject> MakeNodeJson(const UEdGraphNode* Node)
    {
        TSharedRef<FJsonObject> NodeJson = MakeShared<FJsonObject>();
        NodeJson->SetStringField(TEXT("name"), Node->GetName());
        NodeJson->SetStringField(TEXT("class"), Node->GetClass()->GetPathName());
        NodeJson->SetStringField(TEXT("guid"), Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
        NodeJson->SetStringField(TEXT("title"), Node->GetNodeTitle(ENodeTitleType::ListView).ToString());

        TArray<TSharedPtr<FJsonValue>> PinsJson;
        for (const UEdGraphPin* Pin : Node->Pins)
        {
            if (!Pin)
            {
                continue;
            }

            TSharedRef<FJsonObject> PinJson = MakeShared<FJsonObject>();
            PinJson->SetStringField(TEXT("name"), Pin->PinName.ToString());
            PinJson->SetStringField(TEXT("direction"),
                Pin->Direction == EGPD_Input ? TEXT("Input") : TEXT("Output"));
            PinJson->SetStringField(TEXT("category"), Pin->PinType.PinCategory.ToString());
            PinJson->SetStringField(TEXT("subcategory"), Pin->PinType.PinSubCategory.ToString());
            PinJson->SetStringField(TEXT("defaultValue"), Pin->DefaultValue);

            TArray<TSharedPtr<FJsonValue>> LinksJson;
            for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
            {
                if (!LinkedPin || !LinkedPin->GetOwningNode())
                {
                    continue;
                }

                TSharedRef<FJsonObject> LinkJson = MakeShared<FJsonObject>();
                LinkJson->SetStringField(TEXT("node"), LinkedPin->GetOwningNode()->GetName());
                LinkJson->SetStringField(TEXT("pin"), LinkedPin->PinName.ToString());
                LinksJson.Add(MakeShared<FJsonValueObject>(LinkJson));
            }

            PinJson->SetArrayField(TEXT("links"), LinksJson);
            PinsJson.Add(MakeShared<FJsonValueObject>(PinJson));
        }

        NodeJson->SetArrayField(TEXT("pins"), PinsJson);
        return NodeJson;
    }

    static TSharedRef<FJsonObject> MakeGraphJson(const UEdGraph* Graph)
    {
        TSharedRef<FJsonObject> GraphJson = MakeShared<FJsonObject>();
        GraphJson->SetStringField(TEXT("name"), Graph->GetName());
        GraphJson->SetStringField(TEXT("class"), Graph->GetClass()->GetPathName());

        TArray<TSharedPtr<FJsonValue>> NodesJson;
        for (const UEdGraphNode* Node : Graph->Nodes)
        {
            if (Node)
            {
                NodesJson.Add(MakeShared<FJsonValueObject>(MakeNodeJson(Node)));
            }
        }

        GraphJson->SetArrayField(TEXT("nodes"), NodesJson);
        GraphJson->SetNumberField(TEXT("nodeCount"), NodesJson.Num());
        return GraphJson;
    }

    static FString GetGraphKind(const UBlueprint* Blueprint, const UEdGraph* Graph)
    {
        if (Blueprint->UbergraphPages.Contains(const_cast<UEdGraph*>(Graph))) return TEXT("event");
        if (Blueprint->FunctionGraphs.Contains(const_cast<UEdGraph*>(Graph))) return TEXT("function");
        if (Blueprint->MacroGraphs.Contains(const_cast<UEdGraph*>(Graph))) return TEXT("macro");
        if (Blueprint->DelegateSignatureGraphs.Contains(const_cast<UEdGraph*>(Graph))) return TEXT("delegate");
        return TEXT("other");
    }

    static FString ExportGraphNativeText(UEdGraph* Graph)
    {
        if (!Graph) return FString();

        TSet<UObject*> NodesToExport;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node) continue;
            Node->PrepareForCopying();
            NodesToExport.Add(Node);
        }

        FString NativeText;
        if (NodesToExport.Num() > 0)
        {
            FEdGraphUtilities::ExportNodesToText(NodesToExport, NativeText);
        }

        return NativeText;
    }

    static FString MakeTransferPackage(UBlueprint* Blueprint, const FAssetData& Asset, IAssetRegistry& AssetRegistry)
    {
        TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
        Root->SetStringField(TEXT("format"), TEXT("com.lyingtiger88.unreal-ubi"));
        Root->SetNumberField(TEXT("packageVersion"), 1);

        TSharedRef<FJsonObject> Producer = MakeShared<FJsonObject>();
        Producer->SetStringField(TEXT("name"), TEXT("Unreal UBI"));
        Producer->SetStringField(TEXT("version"), TEXT("0.2.0"));
        Root->SetObjectField(TEXT("producer"), Producer);
        Root->SetStringField(TEXT("engineVersion"), FEngineVersion::Current().ToString());

        TSharedRef<FJsonObject> Source = MakeShared<FJsonObject>();
        Source->SetStringField(TEXT("assetName"), Blueprint->GetName());
        Source->SetStringField(TEXT("assetPath"), Asset.GetSoftObjectPath().ToString());
        Source->SetStringField(TEXT("parentClassPath"),
            Blueprint->ParentClass ? Blueprint->ParentClass->GetPathName() : FString());
        Source->SetStringField(TEXT("blueprintType"), LexToString(static_cast<int32>(Blueprint->BlueprintType)));
        Root->SetObjectField(TEXT("source"), Source);

        TArray<UEdGraph*> Graphs;
        Graphs.Append(Blueprint->UbergraphPages);
        Graphs.Append(Blueprint->FunctionGraphs);
        Graphs.Append(Blueprint->MacroGraphs);
        Graphs.Append(Blueprint->DelegateSignatureGraphs);

        TSet<UEdGraph*> SeenGraphs;
        TArray<TSharedPtr<FJsonValue>> GraphsJson;
        for (UEdGraph* Graph : Graphs)
        {
            if (!Graph || SeenGraphs.Contains(Graph)) continue;
            SeenGraphs.Add(Graph);

            TSharedRef<FJsonObject> GraphJson = MakeShared<FJsonObject>();
            GraphJson->SetStringField(TEXT("name"), Graph->GetName());
            GraphJson->SetStringField(TEXT("graphClassPath"), Graph->GetClass()->GetPathName());
            GraphJson->SetStringField(TEXT("kind"), GetGraphKind(Blueprint, Graph));
            GraphJson->SetStringField(TEXT("nativeText"), ExportGraphNativeText(Graph));
            GraphsJson.Add(MakeShared<FJsonValueObject>(GraphJson));
        }
        Root->SetArrayField(TEXT("graphs"), GraphsJson);

        TArray<TSharedPtr<FJsonValue>> VariablesJson;
        for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
        {
            TSharedRef<FJsonObject> VariableJson = MakeShared<FJsonObject>();
            VariableJson->SetStringField(TEXT("name"), Variable.VarName.ToString());

            TSharedRef<FJsonObject> PinTypeJson = MakeShared<FJsonObject>();
            PinTypeJson->SetStringField(TEXT("category"), Variable.VarType.PinCategory.ToString());
            PinTypeJson->SetStringField(TEXT("subcategory"), Variable.VarType.PinSubCategory.ToString());
            PinTypeJson->SetStringField(TEXT("containerType"), LexToString(static_cast<int32>(Variable.VarType.ContainerType)));
            PinTypeJson->SetBoolField(TEXT("isReference"), Variable.VarType.bIsReference);
            PinTypeJson->SetBoolField(TEXT("isConst"), Variable.VarType.bIsConst);
            PinTypeJson->SetBoolField(TEXT("isWeakPointer"), Variable.VarType.bIsWeakPointer);
            if (Variable.VarType.PinSubCategoryObject != nullptr)
            {
                PinTypeJson->SetStringField(TEXT("subcategoryObjectPath"), Variable.VarType.PinSubCategoryObject->GetPathName());
            }
            VariableJson->SetObjectField(TEXT("pinType"), PinTypeJson);
            VariableJson->SetStringField(TEXT("defaultValue"), Variable.DefaultValue);
            VariableJson->SetStringField(TEXT("category"), Variable.Category.ToString());
            VariablesJson.Add(MakeShared<FJsonValueObject>(VariableJson));
        }
        Root->SetArrayField(TEXT("variables"), VariablesJson);

        TArray<TSharedPtr<FJsonValue>> ComponentsJson;
        if (Blueprint->SimpleConstructionScript)
        {
            for (const USCS_Node* ComponentNode : Blueprint->SimpleConstructionScript->GetAllNodes())
            {
                if (!ComponentNode) continue;
                TSharedRef<FJsonObject> ComponentJson = MakeShared<FJsonObject>();
                ComponentJson->SetStringField(TEXT("variableName"), ComponentNode->GetVariableName().ToString());
                ComponentJson->SetStringField(TEXT("componentClassPath"),
                    ComponentNode->ComponentClass ? ComponentNode->ComponentClass->GetPathName() : FString());
                ComponentsJson.Add(MakeShared<FJsonValueObject>(ComponentJson));
            }
        }
        Root->SetArrayField(TEXT("components"), ComponentsJson);

        // Export the transitive hard/soft package dependency closure. This captures
        // animation assets, skeletons, meshes, materials, audio, data assets, plugins,
        // and other referenced packages instead of only the first dependency layer.
        struct FQueuedDependency
        {
            FName PackageName;
            FString Kind;
            int32 Depth = 1;
        };

        TArray<FQueuedDependency> DependencyQueue;
        TMap<FName, FQueuedDependency> UniqueDependencies;
        TSet<FName> VisitedPackages;
        VisitedPackages.Add(Asset.PackageName);
        FQueuedDependency RootDependency;
        RootDependency.PackageName = Asset.PackageName;
        RootDependency.Kind = TEXT("root");
        RootDependency.Depth = 0;
        DependencyQueue.Add(RootDependency);

        int32 QueueIndex = 0;
        bool bDependencyLimitReached = false;
        bool bDependencyDepthLimitReached = false;
        const int32 MaxDependencyPackages = 10000;
        const int32 MaxDependencyDepth = 64;

        while (QueueIndex < DependencyQueue.Num())
        {
            const FQueuedDependency Current = DependencyQueue[QueueIndex++];
            if (Current.Depth >= MaxDependencyDepth)
            {
                bDependencyDepthLimitReached = true;
                continue;
            }

            FAssetRegistryDependencyOptions HardOptions;
            HardOptions.bIncludeHardPackageReferences = true;
            HardOptions.bIncludeSoftPackageReferences = false;
            HardOptions.bIncludeHardManagementReferences = true;
            HardOptions.bIncludeSoftManagementReferences = false;
            HardOptions.bIncludeGamePackageReferences = true;
            HardOptions.bIncludeEditorOnlyPackageReferences = true;

            FAssetRegistryDependencyOptions SoftOptions;
            SoftOptions.bIncludeHardPackageReferences = false;
            SoftOptions.bIncludeSoftPackageReferences = true;
            SoftOptions.bIncludeHardManagementReferences = false;
            SoftOptions.bIncludeSoftManagementReferences = true;
            SoftOptions.bIncludeGamePackageReferences = true;
            SoftOptions.bIncludeEditorOnlyPackageReferences = true;

            TArray<FName> HardDependencies;
            TArray<FName> SoftDependencies;
            AssetRegistry.K2_GetDependencies(Current.PackageName, HardOptions, HardDependencies);
            AssetRegistry.K2_GetDependencies(Current.PackageName, SoftOptions, SoftDependencies);

            auto EnqueueDependency = [&](const FName& Dependency, const TCHAR* Kind)
            {
                if (Dependency.IsNone() || VisitedPackages.Contains(Dependency))
                {
                    if (UniqueDependencies.Contains(Dependency) && FCString::Stricmp(Kind, TEXT("hard")) == 0)
                    {
                        UniqueDependencies[Dependency].Kind = TEXT("hard");
                    }
                    return;
                }

                if (UniqueDependencies.Num() >= MaxDependencyPackages)
                {
                    bDependencyLimitReached = true;
                    return;
                }

                FQueuedDependency Entry;
                Entry.PackageName = Dependency;
                Entry.Kind = Kind;
                Entry.Depth = Current.Depth + 1;
                UniqueDependencies.Add(Dependency, Entry);
                VisitedPackages.Add(Dependency);
                DependencyQueue.Add(Entry);
            };

            for (const FName& Dependency : HardDependencies)
            {
                EnqueueDependency(Dependency, TEXT("hard"));
            }
            for (const FName& Dependency : SoftDependencies)
            {
                EnqueueDependency(Dependency, TEXT("soft"));
            }
        }

        TArray<TSharedPtr<FJsonValue>> DependenciesJson;
        for (const TPair<FName, FQueuedDependency>& DependencyPair : UniqueDependencies)
        {
            const FQueuedDependency& Dependency = DependencyPair.Value;
            TSharedRef<FJsonObject> DependencyJson = MakeShared<FJsonObject>();
            DependencyJson->SetStringField(TEXT("objectPath"), Dependency.PackageName.ToString());
            DependencyJson->SetStringField(TEXT("kind"), Dependency.Kind);
            DependencyJson->SetNumberField(TEXT("depth"), Dependency.Depth);

            TArray<FAssetData> DependencyAssets;
            AssetRegistry.GetAssetsByPackageName(Dependency.PackageName, DependencyAssets, false, false);
            TArray<TSharedPtr<FJsonValue>> AssetPaths;
            TArray<TSharedPtr<FJsonValue>> AssetClassPaths;
            for (const FAssetData& DependencyAsset : DependencyAssets)
            {
                AssetPaths.Add(MakeShared<FJsonValueString>(DependencyAsset.GetSoftObjectPath().ToString()));
                AssetClassPaths.Add(MakeShared<FJsonValueString>(DependencyAsset.AssetClassPath.ToString()));
            }
            DependencyJson->SetArrayField(TEXT("assetPaths"), AssetPaths);
            DependencyJson->SetArrayField(TEXT("assetClassPaths"), AssetClassPaths);
            DependenciesJson.Add(MakeShared<FJsonValueObject>(DependencyJson));
        }
        Root->SetArrayField(TEXT("dependencies"), DependenciesJson);

        TArray<TSharedPtr<FJsonValue>> Diagnostics;
        if (bDependencyLimitReached || bDependencyDepthLimitReached)
        {
            TSharedRef<FJsonObject> LimitDiagnostic = MakeShared<FJsonObject>();
            LimitDiagnostic->SetStringField(TEXT("severity"), TEXT("warning"));
            LimitDiagnostic->SetStringField(TEXT("code"), TEXT("dependency_scan_limit"));
            LimitDiagnostic->SetStringField(TEXT("message"),
                TEXT("The transitive dependency scan reached its package-count or depth safety limit. The package dependency list may be incomplete."));
            LimitDiagnostic->SetStringField(TEXT("subject"), Blueprint->GetPathName());
            Diagnostics.Add(MakeShared<FJsonValueObject>(LimitDiagnostic));
        }
        TSharedRef<FJsonObject> Diagnostic = MakeShared<FJsonObject>();
        Diagnostic->SetStringField(TEXT("severity"), TEXT("warning"));
        Diagnostic->SetStringField(TEXT("code"), TEXT("initial_graph_scope"));
        Diagnostic->SetStringField(TEXT("message"),
            TEXT("This initial package exports the Blueprint graph collections currently enumerated by UBI. Specialized and nested graph families require additional support."));
        Diagnostic->SetStringField(TEXT("subject"), Blueprint->GetPathName());
        Diagnostics.Add(MakeShared<FJsonValueObject>(Diagnostic));
        Root->SetArrayField(TEXT("diagnostics"), Diagnostics);

        FString Output;
        const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
            TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Output);
        FJsonSerializer::Serialize(Root, Writer);
        return Output;
    }

    static bool SaveTransferPackageToFile(const FString& TransferPackage, const FString& SuggestedName)
    {
        IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
        if (!DesktopPlatform)
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("UBI: Desktop platform service is unavailable."));
            return false;
        }

        const void* ParentWindowHandle =
            FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr);

        const FString DefaultDirectory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UBI"), TEXT("Exports"));
        if (!IFileManager::Get().DirectoryExists(*DefaultDirectory))
        {
            IFileManager::Get().MakeDirectory(*DefaultDirectory, true);
        }

        const FString FileTypes = TEXT("Unreal UBI Package (*.ubi.json)|*.ubi.json|JSON files (*.json)|*.json");

        TArray<FString> SelectedFiles;
        const bool bSelected = DesktopPlatform->SaveFileDialog(
            ParentWindowHandle,
            TEXT("Export Unreal UBI Transfer Package"),
            DefaultDirectory,
            SuggestedName + TEXT(".ubi.json"),
            FileTypes,
            EFileDialogFlags::None,
            SelectedFiles);

        if (!bSelected || SelectedFiles.Num() == 0)
        {
            return false;
        }

        const FString OutputPath = SelectedFiles[0];
        const FString OutputDirectory = FPaths::GetPath(OutputPath);
        if (!IFileManager::Get().DirectoryExists(*OutputDirectory))
        {
            IFileManager::Get().MakeDirectory(*OutputDirectory, true);
        }

        if (!FFileHelper::SaveStringToFile(
            TransferPackage,
            *OutputPath,
            FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("UBI: Failed to save transfer package: %s"), *OutputPath);
            return false;
        }

        UE_LOG(LogUnrealUBI, Display, TEXT("UBI: Transfer package exported: %s (%d characters)."),
            *OutputPath, TransferPackage.Len());
        return true;
    }

    static TSharedRef<FJsonObject> MakeBlueprintJson(UBlueprint* Blueprint, const FAssetData& Asset, IAssetRegistry& AssetRegistry)
    {
        TSharedRef<FJsonObject> BlueprintJson = MakeShared<FJsonObject>();
        BlueprintJson->SetStringField(TEXT("name"), Blueprint->GetName());
        BlueprintJson->SetStringField(TEXT("assetPath"), Asset.GetSoftObjectPath().ToString());
        BlueprintJson->SetStringField(TEXT("parentClass"),
            Blueprint->ParentClass ? Blueprint->ParentClass->GetPathName() : FString());

        TArray<TSharedPtr<FJsonValue>> VariablesJson;
        for (const FBPVariableDescription& Variable : Blueprint->NewVariables)
        {
            TSharedRef<FJsonObject> VariableJson = MakeShared<FJsonObject>();
            VariableJson->SetStringField(TEXT("name"), Variable.VarName.ToString());
            VariableJson->SetStringField(TEXT("category"), Variable.VarType.PinCategory.ToString());
            VariableJson->SetStringField(TEXT("subcategory"), Variable.VarType.PinSubCategory.ToString());
            VariableJson->SetStringField(TEXT("defaultValue"), Variable.DefaultValue);
            if (Variable.VarType.PinSubCategoryObject != nullptr)
            {
                VariableJson->SetStringField(TEXT("typeObject"),
                    Variable.VarType.PinSubCategoryObject->GetPathName());
            }
            VariablesJson.Add(MakeShared<FJsonValueObject>(VariableJson));
        }
        BlueprintJson->SetArrayField(TEXT("variables"), VariablesJson);

        TArray<FName> PackageDependencies;
        AssetRegistry.GetDependencies(Asset.PackageName, PackageDependencies);
        TArray<TSharedPtr<FJsonValue>> DependenciesJson;
        for (const FName& Dependency : PackageDependencies)
        {
            DependenciesJson.Add(MakeShared<FJsonValueString>(Dependency.ToString()));
        }
        BlueprintJson->SetArrayField(TEXT("packageDependencies"), DependenciesJson);

        TArray<TSharedPtr<FJsonValue>> ComponentsJson;
        if (Blueprint->SimpleConstructionScript)
        {
            for (const USCS_Node* ComponentNode : Blueprint->SimpleConstructionScript->GetAllNodes())
            {
                if (!ComponentNode)
                {
                    continue;
                }

                TSharedRef<FJsonObject> ComponentJson = MakeShared<FJsonObject>();
                ComponentJson->SetStringField(TEXT("variableName"), ComponentNode->GetVariableName().ToString());
                ComponentJson->SetStringField(TEXT("componentClass"),
                    ComponentNode->ComponentClass ? ComponentNode->ComponentClass->GetPathName() : FString());
                ComponentsJson.Add(MakeShared<FJsonValueObject>(ComponentJson));
            }
        }
        BlueprintJson->SetArrayField(TEXT("components"), ComponentsJson);

        // Collect the graph arrays exposed by UBlueprint directly.
        // FBlueprintEditorUtils::GetAllGraphs is not available in UE 5.8.
        TArray<UEdGraph*> Graphs;
        Graphs.Append(Blueprint->UbergraphPages);
        Graphs.Append(Blueprint->FunctionGraphs);
        Graphs.Append(Blueprint->MacroGraphs);
        Graphs.Append(Blueprint->DelegateSignatureGraphs);

        // Avoid duplicate graph entries if an asset references a graph in
        // more than one collection.
        TSet<UEdGraph*> UniqueGraphs;
        Graphs.RemoveAll([&UniqueGraphs](UEdGraph* Graph)
        {
            if (!Graph || UniqueGraphs.Contains(Graph))
            {
                return true;
            }

            UniqueGraphs.Add(Graph);
            return false;
        });

        TArray<TSharedPtr<FJsonValue>> GraphsJson;
        for (const UEdGraph* Graph : Graphs)
        {
            if (Graph)
            {
                GraphsJson.Add(MakeShared<FJsonValueObject>(MakeGraphJson(Graph)));
            }
        }
        BlueprintJson->SetArrayField(TEXT("graphs"), GraphsJson);
        BlueprintJson->SetNumberField(TEXT("graphCount"), GraphsJson.Num());

        return BlueprintJson;
    }
}

class FUnrealUBIModule final : public IModuleInterface
{
public:
    virtual void StartupModule() override
    {
        DumpCommand = IConsoleManager::Get().RegisterConsoleCommand(
            TEXT("UBI.Dump"),
            TEXT("Scan project Blueprint assets and export graph data to Saved/UBI/BlueprintReport.json"),
            FConsoleCommandDelegate::CreateRaw(this, &FUnrealUBIModule::DumpBlueprints),
            ECVF_Default);

        MigrationCommand = IConsoleManager::Get().RegisterConsoleCommand(
            TEXT("UBI.MigrateSelection"),
            TEXT("Stage the selected Content Browser assets and their project dependency closure for the UBI migration spike."),
            FConsoleCommandDelegate::CreateStatic(&UnrealUBI::RunMigrationSpike),
            ECVF_Default);

        UToolMenus::RegisterStartupCallback(
            FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FUnrealUBIModule::RegisterMenus));

        UE_LOG(LogUnrealUBI, Display, TEXT("Unreal UBI loaded. Open a Blueprint and click UBI in its toolbar."));
    }

    virtual void ShutdownModule() override
    {
        if (DumpCommand)
        {
            IConsoleManager::Get().UnregisterConsoleObject(DumpCommand, false);
            DumpCommand = nullptr;
        }

        if (MigrationCommand)
        {
            IConsoleManager::Get().UnregisterConsoleObject(MigrationCommand, false);
            MigrationCommand = nullptr;
        }

        UToolMenus::UnRegisterStartupCallback(this);
        UToolMenus::UnregisterOwner(this);
    }

private:
    IConsoleObject* DumpCommand = nullptr;
    IConsoleObject* MigrationCommand = nullptr;

    void RegisterMenus()
    {
        UToolMenu* Toolbar = UToolMenus::Get()->ExtendMenu(TEXT("AssetEditor.BlueprintEditor.ToolBar"));
        if (!Toolbar)
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("Could not extend Blueprint Editor toolbar."));
            return;
        }

        FToolMenuSection& Section = Toolbar->FindOrAddSection(TEXT("UnrealUBI"));
        FToolMenuEntry Entry = FToolMenuEntry::InitToolBarButton(
            TEXT("UnrealUBI.ReadActiveBlueprint"),
            FToolUIAction(FToolMenuExecuteAction::CreateRaw(this, &FUnrealUBIModule::ReadActiveBlueprint)),
            FText::FromString(TEXT("UBI")),
            FText::FromString(TEXT("Read the Blueprint currently open in this editor and show its structure as text.")),
            FSlateIcon(),
            EUserInterfaceActionType::Button,
            NAME_None);
        Section.AddEntry(Entry);
    }

    void ReadActiveBlueprint(const FToolMenuContext& Context)
    {
        const UBlueprintEditorToolMenuContext* BlueprintContext =
            Context.FindContext<UBlueprintEditorToolMenuContext>();

        UBlueprint* Blueprint = BlueprintContext ? BlueprintContext->GetBlueprintObj() : nullptr;
        if (!Blueprint)
        {
            UE_LOG(LogUnrealUBI, Warning, TEXT("UBI: No active Blueprint was found in this editor context."));
            return;
        }

        FAssetRegistryModule& AssetRegistryModule =
            FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));

        const FAssetData Asset = AssetRegistryModule.Get().GetAssetByObjectPath(FSoftObjectPath(Blueprint));
        TSharedRef<FJsonObject> BlueprintJson =
            UnrealUBI::MakeBlueprintJson(Blueprint, Asset, AssetRegistryModule.Get());

        FString Output;
        const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
            TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Output);

        if (!FJsonSerializer::Serialize(BlueprintJson, Writer))
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("UBI: Could not serialize Blueprint %s."), *Blueprint->GetName());
            return;
        }

        const FString TransferPackage = UnrealUBI::MakeTransferPackage(Blueprint, Asset, AssetRegistryModule.Get());
        ShowBlueprintWindow(Blueprint, Output, TransferPackage);
    }


    void ValidateTransferPackage()
    {
        IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
        if (!DesktopPlatform)
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("UBI: Desktop platform service is unavailable."));
            return;
        }

        const void* ParentWindowHandle =
            FSlateApplication::Get().FindBestParentWindowHandleForDialogs(nullptr);

        TArray<FString> SelectedFiles;
        const bool bSelected = DesktopPlatform->OpenFileDialog(
            ParentWindowHandle,
            TEXT("Select Unreal UBI Transfer Package"),
            FPaths::ProjectSavedDir(),
            FString(),
            TEXT("Unreal UBI Package (*.ubi.json)|*.ubi.json|JSON files (*.json)|*.json"),
            EFileDialogFlags::None,
            SelectedFiles);

        if (!bSelected || SelectedFiles.Num() == 0)
        {
            return;
        }

        FString JsonText;
        if (!FFileHelper::LoadFileToString(JsonText, *SelectedFiles[0]))
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("UBI: Could not read package file: %s"), *SelectedFiles[0]);
            return;
        }

        TSharedPtr<FJsonObject> Root;
        const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
        if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("UBI: The selected file is not valid JSON."));
            return;
        }

        int32 ErrorCount = 0;
        int32 WarningCount = 0;
        FString Report;
        auto AddLine = [&Report](const FString& Line)
        {
            Report += Line + TEXT("\n");
        };

        FString Format;
        if (!Root->TryGetStringField(TEXT("format"), Format) ||
            Format != TEXT("com.lyingtiger88.unreal-ubi"))
        {
            AddLine(TEXT("[ERROR] Unsupported or missing package format."));
            ++ErrorCount;
        }
        else
        {
            AddLine(FString::Printf(TEXT("[OK] Format: %s"), *Format));
        }

        double PackageVersion = 0.0;
        if (!Root->TryGetNumberField(TEXT("packageVersion"), PackageVersion) ||
            PackageVersion != 1.0)
        {
            AddLine(TEXT("[ERROR] Unsupported or missing package version. Expected version 1."));
            ++ErrorCount;
        }
        else
        {
            AddLine(TEXT("[OK] Package version: 1"));
        }

        FString PackageEngineVersion;
        Root->TryGetStringField(TEXT("engineVersion"), PackageEngineVersion);
        const FString CurrentEngineVersion = FEngineVersion::Current().ToString();
        if (PackageEngineVersion.IsEmpty())
        {
            AddLine(TEXT("[ERROR] Missing engineVersion."));
            ++ErrorCount;
        }
        else if (PackageEngineVersion != CurrentEngineVersion)
        {
            AddLine(FString::Printf(TEXT("[WARNING] Engine version differs. Package: %s | Current: %s"),
                *PackageEngineVersion, *CurrentEngineVersion));
            ++WarningCount;
        }
        else
        {
            AddLine(FString::Printf(TEXT("[OK] Engine version: %s"), *PackageEngineVersion));
        }

        const TSharedPtr<FJsonObject>* SourceObject = nullptr;
        FString AssetName;
        FString ParentClassPath;
        if (!Root->TryGetObjectField(TEXT("source"), SourceObject) ||
            !SourceObject || !SourceObject->IsValid())
        {
            AddLine(TEXT("[ERROR] Missing source descriptor."));
            ++ErrorCount;
        }
        else
        {
            (*SourceObject)->TryGetStringField(TEXT("assetName"), AssetName);
            (*SourceObject)->TryGetStringField(TEXT("parentClassPath"), ParentClassPath);
            AddLine(FString::Printf(TEXT("Source Blueprint: %s"), *AssetName));
            if (ParentClassPath.IsEmpty())
            {
                AddLine(TEXT("[ERROR] Missing parent class path."));
                ++ErrorCount;
            }
            else
            {
                AddLine(FString::Printf(TEXT("Parent class: %s"), *ParentClassPath));
                AddLine(TEXT("[INFO] Parent-class resolution has not been attempted."));
            }
        }

        const TArray<TSharedPtr<FJsonValue>>* Graphs = nullptr;
        int32 GraphCount = 0;
        int32 EmptyGraphCount = 0;
        int64 NativeTextBytes = 0;
        TSet<FString> GraphNames;

        if (!Root->TryGetArrayField(TEXT("graphs"), Graphs) || !Graphs)
        {
            AddLine(TEXT("[ERROR] Missing graphs array."));
            ++ErrorCount;
        }
        else
        {
            GraphCount = Graphs->Num();
            for (const TSharedPtr<FJsonValue>& GraphValue : *Graphs)
            {
                const TSharedPtr<FJsonObject> GraphObject = GraphValue.IsValid() ? GraphValue->AsObject() : nullptr;
                if (!GraphObject.IsValid())
                {
                    AddLine(TEXT("[ERROR] A graph entry is not a JSON object."));
                    ++ErrorCount;
                    continue;
                }

                FString GraphName;
                FString GraphKind;
                FString NativeText;
                GraphObject->TryGetStringField(TEXT("name"), GraphName);
                GraphObject->TryGetStringField(TEXT("kind"), GraphKind);
                GraphObject->TryGetStringField(TEXT("nativeText"), NativeText);

                if (GraphName.IsEmpty())
                {
                    AddLine(TEXT("[ERROR] A graph has no name."));
                    ++ErrorCount;
                }
                else if (GraphNames.Contains(GraphName))
                {
                    AddLine(FString::Printf(TEXT("[ERROR] Duplicate graph name: %s"), *GraphName));
                    ++ErrorCount;
                }
                else
                {
                    GraphNames.Add(GraphName);
                }

                if (NativeText.IsEmpty())
                {
                    ++EmptyGraphCount;
                    AddLine(FString::Printf(TEXT("[ERROR] Graph has an empty nativeText payload: %s"), *GraphName));
                    ++ErrorCount;
                }
                else
                {
                    NativeTextBytes += static_cast<int64>(FTCHARToUTF8(*NativeText).Length());
                }

                const bool bKnownKind =
                    GraphKind == TEXT("event") ||
                    GraphKind == TEXT("function") ||
                    GraphKind == TEXT("macro") ||
                    GraphKind == TEXT("delegate") ||
                    GraphKind == TEXT("construction") ||
                    GraphKind == TEXT("animation") ||
                    GraphKind == TEXT("state_machine") ||
                    GraphKind == TEXT("other");

                if (!bKnownKind)
                {
                    AddLine(FString::Printf(TEXT("[WARNING] Unknown graph kind '%s' on %s."),
                        *GraphKind, *GraphName));
                    ++WarningCount;
                }
            }

            AddLine(FString::Printf(TEXT("Graphs: %d | Empty payloads: %d | Native text: %.2f MB"),
                GraphCount, EmptyGraphCount, static_cast<double>(NativeTextBytes) / (1024.0 * 1024.0)));
        }

        const TArray<TSharedPtr<FJsonValue>>* Variables = nullptr;
        int32 VariableCount = 0;
        if (Root->TryGetArrayField(TEXT("variables"), Variables) && Variables)
        {
            VariableCount = Variables->Num();
            TSet<FString> VariableNames;
            for (const TSharedPtr<FJsonValue>& VariableValue : *Variables)
            {
                const TSharedPtr<FJsonObject> VariableObject =
                    VariableValue.IsValid() ? VariableValue->AsObject() : nullptr;
                FString VariableName;
                if (!VariableObject.IsValid() ||
                    !VariableObject->TryGetStringField(TEXT("name"), VariableName) ||
                    VariableName.IsEmpty())
                {
                    AddLine(TEXT("[ERROR] A variable entry is malformed or has no name."));
                    ++ErrorCount;
                }
                else if (VariableNames.Contains(VariableName))
                {
                    AddLine(FString::Printf(TEXT("[ERROR] Duplicate variable name: %s"), *VariableName));
                    ++ErrorCount;
                }
                else
                {
                    VariableNames.Add(VariableName);
                }
            }
        }
        else
        {
            AddLine(TEXT("[ERROR] Missing variables array."));
            ++ErrorCount;
        }

        FAssetRegistryModule& AssetRegistryModule =
            FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
        IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

        auto ResolveClassPath = [](const FString& ClassPath) -> UClass*
        {
            if (ClassPath.IsEmpty()) return nullptr;
            return StaticLoadClass(UObject::StaticClass(), nullptr, *ClassPath);
        };

        if (!ParentClassPath.IsEmpty())
        {
            if (ResolveClassPath(ParentClassPath))
            {
                AddLine(TEXT("[RESOLVED] Parent class is available in the destination project."));
            }
            else
            {
                AddLine(FString::Printf(TEXT("[ERROR] Parent class could not be resolved: %s"), *ParentClassPath));
                ++ErrorCount;
            }
        }

        int32 ResolvedGraphClasses = 0;
        int32 MissingGraphClasses = 0;
        if (Graphs)
        {
            for (const TSharedPtr<FJsonValue>& GraphValue : *Graphs)
            {
                const TSharedPtr<FJsonObject> GraphObject = GraphValue.IsValid() ? GraphValue->AsObject() : nullptr;
                FString GraphName;
                FString GraphClassPath;
                if (!GraphObject.IsValid()) continue;
                GraphObject->TryGetStringField(TEXT("name"), GraphName);
                GraphObject->TryGetStringField(TEXT("graphClassPath"), GraphClassPath);
                if (ResolveClassPath(GraphClassPath))
                {
                    ++ResolvedGraphClasses;
                }
                else
                {
                    ++MissingGraphClasses;
                    AddLine(FString::Printf(TEXT("[ERROR] Graph class unavailable: %s (%s)"),
                        *GraphName, *GraphClassPath));
                    ++ErrorCount;
                }
            }
        }
        AddLine(FString::Printf(TEXT("Graph classes: %d resolved | %d missing"),
            ResolvedGraphClasses, MissingGraphClasses));

        const TArray<TSharedPtr<FJsonValue>>* Components = nullptr;
        const int32 ComponentCount =
            Root->TryGetArrayField(TEXT("components"), Components) && Components ? Components->Num() : 0;
        if (!Components)
        {
            AddLine(TEXT("[ERROR] Missing components array."));
            ++ErrorCount;
        }
        else
        {
            int32 ResolvedComponents = 0;
            for (const TSharedPtr<FJsonValue>& ComponentValue : *Components)
            {
                const TSharedPtr<FJsonObject> ComponentObject =
                    ComponentValue.IsValid() ? ComponentValue->AsObject() : nullptr;
                FString VariableName;
                FString ComponentClassPath;
                if (!ComponentObject.IsValid() ||
                    !ComponentObject->TryGetStringField(TEXT("componentClassPath"), ComponentClassPath) ||
                    ComponentClassPath.IsEmpty())
                {
                    AddLine(TEXT("[ERROR] Component descriptor is missing componentClassPath."));
                    ++ErrorCount;
                    continue;
                }

                ComponentObject->TryGetStringField(TEXT("variableName"), VariableName);
                if (ResolveClassPath(ComponentClassPath))
                {
                    ++ResolvedComponents;
                }
                else
                {
                    AddLine(FString::Printf(TEXT("[ERROR] Component class unavailable: %s (%s)"),
                        *VariableName, *ComponentClassPath));
                    ++ErrorCount;
                }
            }
            AddLine(FString::Printf(TEXT("Component classes: %d resolved | %d total"),
                ResolvedComponents, ComponentCount));
        }

        int32 ResolvedVariableTypeObjects = 0;
        int32 MissingVariableTypeObjects = 0;
        if (Variables)
        {
            for (const TSharedPtr<FJsonValue>& VariableValue : *Variables)
            {
                const TSharedPtr<FJsonObject> VariableObject =
                    VariableValue.IsValid() ? VariableValue->AsObject() : nullptr;
                const TSharedPtr<FJsonObject>* PinTypeObject = nullptr;
                if (!VariableObject.IsValid() ||
                    !VariableObject->TryGetObjectField(TEXT("pinType"), PinTypeObject) ||
                    !PinTypeObject || !PinTypeObject->IsValid())
                {
                    continue;
                }

                FString TypeObjectPath;
                if (!(*PinTypeObject)->TryGetStringField(TEXT("subcategoryObjectPath"), TypeObjectPath) ||
                    TypeObjectPath.IsEmpty())
                {
                    continue;
                }

                FString VariableName;
                VariableObject->TryGetStringField(TEXT("name"), VariableName);
                if (StaticLoadObject(UObject::StaticClass(), nullptr, *TypeObjectPath))
                {
                    ++ResolvedVariableTypeObjects;
                }
                else
                {
                    ++MissingVariableTypeObjects;
                    AddLine(FString::Printf(TEXT("[ERROR] Variable type object unavailable: %s (%s)"),
                        *VariableName, *TypeObjectPath));
                    ++ErrorCount;
                }
            }
        }
        AddLine(FString::Printf(TEXT("Variable type objects: %d resolved | %d missing"),
            ResolvedVariableTypeObjects, MissingVariableTypeObjects));

        const TArray<TSharedPtr<FJsonValue>>* Dependencies = nullptr;
        const int32 DependencyCount =
            Root->TryGetArrayField(TEXT("dependencies"), Dependencies) && Dependencies ? Dependencies->Num() : 0;
        if (!Dependencies)
        {
            AddLine(TEXT("[ERROR] Missing dependencies array."));
            ++ErrorCount;
        }
        else
        {
            int32 ResolvedDependencies = 0;
            int32 MissingHardDependencies = 0;
            int32 MissingSoftDependencies = 0;
            int32 AnimationRelatedAssets = 0;
            int32 MeshAssets = 0;
            int32 MaterialAssets = 0;
            int32 AudioAssets = 0;
            int32 OtherAssets = 0;

            for (const TSharedPtr<FJsonValue>& DependencyValue : *Dependencies)
            {
                const TSharedPtr<FJsonObject> DependencyObject =
                    DependencyValue.IsValid() ? DependencyValue->AsObject() : nullptr;
                FString ObjectPath;
                FString Kind;
                if (!DependencyObject.IsValid() ||
                    !DependencyObject->TryGetStringField(TEXT("objectPath"), ObjectPath) ||
                    ObjectPath.IsEmpty())
                {
                    AddLine(TEXT("[ERROR] Malformed dependency descriptor."));
                    ++ErrorCount;
                    continue;
                }
                DependencyObject->TryGetStringField(TEXT("kind"), Kind);

                const FName PackageName(*ObjectPath);
                TArray<FAssetData> DependencyAssets;
                const bool bHasAssetData =
                    AssetRegistry.GetAssetsByPackageName(PackageName, DependencyAssets, false, false)
                    && DependencyAssets.Num() > 0;
                const bool bNativePackage = ObjectPath.StartsWith(TEXT("/Script/")) &&
                    FindPackage(nullptr, *ObjectPath) != nullptr;

                if (bHasAssetData || bNativePackage)
                {
                    ++ResolvedDependencies;
                    for (const FAssetData& DependencyAsset : DependencyAssets)
                    {
                        const FString ClassPath = DependencyAsset.AssetClassPath.ToString();
                        if (ClassPath.Contains(TEXT("Anim")) || ClassPath.Contains(TEXT("Skeleton")) ||
                            ClassPath.Contains(TEXT("Pose")))
                        {
                            ++AnimationRelatedAssets;
                        }
                        else if (ClassPath.Contains(TEXT("Mesh")) || ClassPath.Contains(TEXT("Skeletal")))
                        {
                            ++MeshAssets;
                        }
                        else if (ClassPath.Contains(TEXT("Material")) || ClassPath.Contains(TEXT("Texture")))
                        {
                            ++MaterialAssets;
                        }
                        else if (ClassPath.Contains(TEXT("Sound")) || ClassPath.Contains(TEXT("Audio")))
                        {
                            ++AudioAssets;
                        }
                        else
                        {
                            ++OtherAssets;
                        }
                    }
                }
                else if (Kind == TEXT("hard"))
                {
                    ++MissingHardDependencies;
                    AddLine(FString::Printf(TEXT("[ERROR] Missing hard dependency: %s"), *ObjectPath));
                    ++ErrorCount;
                }
                else if (Kind == TEXT("soft"))
                {
                    ++MissingSoftDependencies;
                    AddLine(FString::Printf(TEXT("[WARNING] Missing soft dependency: %s"), *ObjectPath));
                    ++WarningCount;
                }
                else
                {
                    ++MissingSoftDependencies;
                    AddLine(FString::Printf(TEXT("[WARNING] Dependency could not be resolved (kind=%s): %s"),
                        *Kind, *ObjectPath));
                    ++WarningCount;
                }
            }

            AddLine(FString::Printf(
                TEXT("Dependencies: %d resolved | %d missing hard | %d missing soft"),
                ResolvedDependencies, MissingHardDependencies, MissingSoftDependencies));
            AddLine(FString::Printf(
                TEXT("Destination asset types: Animation/Skeleton %d | Mesh %d | Material/Texture %d | Audio %d | Other %d"),
                AnimationRelatedAssets, MeshAssets, MaterialAssets, AudioAssets, OtherAssets));
        }

        const TArray<TSharedPtr<FJsonValue>>* Diagnostics = nullptr;
        const int32 DiagnosticCount =
            Root->TryGetArrayField(TEXT("diagnostics"), Diagnostics) && Diagnostics ? Diagnostics->Num() : 0;
        if (!Diagnostics)
        {
            AddLine(TEXT("[ERROR] Missing diagnostics array."));
            ++ErrorCount;
        }
        else
        {
            for (const TSharedPtr<FJsonValue>& DiagnosticValue : *Diagnostics)
            {
                const TSharedPtr<FJsonObject> DiagnosticObject =
                    DiagnosticValue.IsValid() ? DiagnosticValue->AsObject() : nullptr;
                FString Severity;
                FString Code;
                FString Message;
                if (DiagnosticObject.IsValid())
                {
                    DiagnosticObject->TryGetStringField(TEXT("severity"), Severity);
                    DiagnosticObject->TryGetStringField(TEXT("code"), Code);
                    DiagnosticObject->TryGetStringField(TEXT("message"), Message);
                    if (Severity == TEXT("error"))
                    {
                        ++ErrorCount;
                    }
                    else if (Severity == TEXT("warning"))
                    {
                        ++WarningCount;
                    }
                    AddLine(FString::Printf(TEXT("[PACKAGE %s] %s: %s"),
                        *Severity.ToUpper(), *Code, *Message));
                }
                else
                {
                    AddLine(TEXT("[ERROR] A diagnostic entry is malformed."));
                    ++ErrorCount;
                }
            }
        }

        AddLine(FString::Printf(TEXT("Variables: %d | Components: %d | Dependencies: %d | Diagnostics: %d"),
            VariableCount, ComponentCount, DependencyCount, DiagnosticCount));
        AddLine(FString::Printf(TEXT("Preflight result: %s | Errors: %d | Warnings: %d"),
            ErrorCount == 0 ? TEXT("STRUCTURALLY VALID") : TEXT("BLOCKED"),
            ErrorCount, WarningCount));
        AddLine(TEXT(""));
        AddLine(TEXT("This is a read-only structural check. No Blueprint asset was created or modified."));
        AddLine(TEXT("This preflight resolves classes and the exported transitive package dependency closure using the destination Asset Registry."));
        AddLine(TEXT("Asset Registry resolution confirms package/class availability, not runtime compatibility or complete animation retargetability."));

        TSharedRef<SWindow> ReportWindow = SNew(SWindow)
            .Title(FText::FromString(TEXT("UBI - Package Preflight")))
            .ClientSize(FVector2D(850.0f, 650.0f))
            .SupportsMaximize(true)
            .SupportsMinimize(true);

        ReportWindow->SetContent(
            SNew(SBorder)
            .Padding(8.0f)
            .BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot()
                .FillHeight(1.0f)
                .Padding(4.0f)
                [
                    SNew(SMultiLineEditableTextBox)
                    .Text(FText::FromString(Report))
                    .IsReadOnly(true)
                    .AutoWrapText(true)
                ]
            ]);

        FSlateApplication::Get().AddWindow(ReportWindow);
        UE_LOG(LogUnrealUBI, Display, TEXT("UBI: Package preflight completed. Errors: %d, Warnings: %d."),
            ErrorCount, WarningCount);
    }

    void ShowBlueprintWindow(UBlueprint* Blueprint, const FString& Output, const FString& TransferPackage)
    {
        const FString WindowTitle = FString::Printf(TEXT("UBI - %s"), *Blueprint->GetName());
        const FString ClipboardText = Output;
        const FString TransferClipboardText = TransferPackage;

        TSharedRef<SWindow> Window = SNew(SWindow)
            .Title(FText::FromString(WindowTitle))
            .ClientSize(FVector2D(1000.0f, 720.0f))
            .SupportsMaximize(true)
            .SupportsMinimize(true);

        Window->SetContent(
            SNew(SBorder)
            .Padding(8.0f)
            .BorderImage(FAppStyle::GetBrush(TEXT("ToolPanel.GroupBorder")))
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot()
                .AutoHeight()
                .Padding(4.0f)
                [
                    SNew(STextBlock)
                    .Text(FText::FromString(FString::Printf(
                        TEXT("Blueprint: %s    |    Graphs: %d    |    Variables: %d"),
                        *Blueprint->GetName(),
                        BlueprintJsonGraphCount(Blueprint),
                        Blueprint->NewVariables.Num())))
                ]
                + SVerticalBox::Slot()
                .FillHeight(1.0f)
                .Padding(4.0f)
                [
                    SNew(SMultiLineEditableTextBox)
                    .Text(FText::FromString(ClipboardText))
                    .IsReadOnly(true)
                    .AutoWrapText(false)
                ]
                + SVerticalBox::Slot()
                .AutoHeight()
                .HAlign(HAlign_Right)
                .Padding(4.0f)
                [
                    SNew(SButton)
                    .Text(FText::FromString(TEXT("Copy Blueprint Text")))
                    .OnClicked_Lambda([ClipboardText]()
                    {
                        FPlatformApplicationMisc::ClipboardCopy(*ClipboardText);
                        return FReply::Handled();
                    })
                ]
                + SVerticalBox::Slot()
                .AutoHeight()
                .HAlign(HAlign_Right)
                .Padding(4.0f)
                [
                    SNew(SButton)
                    .Text(FText::FromString(TEXT("Copy UBI Transfer Package")))
                    .OnClicked_Lambda([TransferClipboardText]()
                    {
                        FPlatformApplicationMisc::ClipboardCopy(*TransferClipboardText);
                        return FReply::Handled();
                    })
                ]
                + SVerticalBox::Slot()
                .AutoHeight()
                .HAlign(HAlign_Right)
                .Padding(4.0f)
                [
                    SNew(SButton)
                    .Text(FText::FromString(TEXT("Validate UBI Package")))
                    .OnClicked_Lambda([this]()
                    {
                        ValidateTransferPackage();
                        return FReply::Handled();
                    })
                ]

                + SVerticalBox::Slot()
                .AutoHeight()
                .HAlign(HAlign_Right)
                .Padding(4.0f)
                [
                    SNew(SButton)
                    .Text(FText::FromString(TEXT("Export UBI Package to File")))
                    .OnClicked_Lambda([TransferClipboardText, BlueprintName = Blueprint->GetName()]()
                    {
                        UnrealUBI::SaveTransferPackageToFile(TransferClipboardText, BlueprintName);
                        return FReply::Handled();
                    })
                ]
            ]);

        FSlateApplication::Get().AddWindow(Window);
    }

    int32 BlueprintJsonGraphCount(const UBlueprint* Blueprint) const
    {
        if (!Blueprint)
        {
            return 0;
        }
        return Blueprint->UbergraphPages.Num()
            + Blueprint->FunctionGraphs.Num()
            + Blueprint->MacroGraphs.Num()
            + Blueprint->DelegateSignatureGraphs.Num();
    }

    void DumpBlueprints()
    {
        FAssetRegistryModule& AssetRegistryModule =
            FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));

        FARFilter Filter;
        Filter.ClassPaths.Add(UBlueprint::StaticClass()->GetClassPathName());
        Filter.bRecursiveClasses = true;

        TArray<FAssetData> Assets;
        AssetRegistryModule.Get().GetAssets(Filter, Assets);

        TArray<TSharedPtr<FJsonValue>> BlueprintsJson;
        int32 BlueprintCount = 0;
        int32 GraphCount = 0;
        int32 NodeCount = 0;

        for (const FAssetData& Asset : Assets)
        {
            UBlueprint* Blueprint = Cast<UBlueprint>(Asset.GetAsset());
            if (!Blueprint)
            {
                continue;
            }

            TSharedRef<FJsonObject> BlueprintJson =
                UnrealUBI::MakeBlueprintJson(Blueprint, Asset, AssetRegistryModule.Get());

            const TArray<TSharedPtr<FJsonValue>>* Graphs = nullptr;
            if (BlueprintJson->TryGetArrayField(TEXT("graphs"), Graphs) && Graphs)
            {
                GraphCount += Graphs->Num();
                for (const TSharedPtr<FJsonValue>& GraphValue : *Graphs)
                {
                    const TSharedPtr<FJsonObject> GraphObject = GraphValue->AsObject();
                    const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
                    if (GraphObject && GraphObject->TryGetArrayField(TEXT("nodes"), Nodes) && Nodes)
                    {
                        NodeCount += Nodes->Num();
                    }
                }
            }

            BlueprintsJson.Add(MakeShared<FJsonValueObject>(BlueprintJson));
            ++BlueprintCount;
        }

        TSharedRef<FJsonObject> RootJson = MakeShared<FJsonObject>();
        RootJson->SetStringField(TEXT("tool"), TEXT("Unreal UBI"));
        RootJson->SetStringField(TEXT("schemaVersion"), TEXT("1.0"));
        RootJson->SetStringField(TEXT("engineVersion"), FEngineVersion::Current().ToString());
        RootJson->SetStringField(TEXT("projectName"), FApp::GetProjectName());
        RootJson->SetStringField(TEXT("generatedAt"), FDateTime::UtcNow().ToIso8601());
        RootJson->SetNumberField(TEXT("blueprintCount"), BlueprintCount);
        RootJson->SetNumberField(TEXT("graphCount"), GraphCount);
        RootJson->SetNumberField(TEXT("nodeCount"), NodeCount);
        RootJson->SetArrayField(TEXT("blueprints"), BlueprintsJson);

        FString Output;
        const TSharedRef<TJsonWriter<>> Writer =
            TJsonWriterFactory<>::Create(&Output);
        if (!FJsonSerializer::Serialize(RootJson, Writer))
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("Failed to serialize Blueprint report."));
            return;
        }

        const FString OutputDirectory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("UBI"));
        IFileManager::Get().MakeDirectory(*OutputDirectory, true);

        const FString OutputFile = FPaths::Combine(OutputDirectory, TEXT("BlueprintReport.json"));
        if (!FFileHelper::SaveStringToFile(Output, *OutputFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            UE_LOG(LogUnrealUBI, Error, TEXT("Failed to write report: %s"), *OutputFile);
            return;
        }

        UE_LOG(LogUnrealUBI, Display,
            TEXT("UBI scan complete: %d Blueprints, %d graphs, %d nodes. Report: %s"),
            BlueprintCount, GraphCount, NodeCount, *OutputFile);
    }
};

IMPLEMENT_MODULE(FUnrealUBIModule, UnrealUBI)