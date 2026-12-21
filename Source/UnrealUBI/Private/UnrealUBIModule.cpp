#include "Modules/ModuleManager.h"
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
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/EngineVersion.h"
#include "Misc/App.h"
#include "HAL/FileManager.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Dom/JsonObject.h"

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

        UE_LOG(LogUnrealUBI, Display, TEXT("Unreal UBI loaded. Run UBI.Dump in the Output Log console."));
    }

    virtual void ShutdownModule() override
    {
        if (DumpCommand)
        {
            IConsoleManager::Get().UnregisterConsoleObject(DumpCommand, false);
            DumpCommand = nullptr;
        }
    }

private:
    IConsoleObject* DumpCommand = nullptr;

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