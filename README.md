# Unreal UBI

An editor-only Unreal Engine 5.8 plugin for Blueprint inspection and hybrid Blueprint transfer.

## Current capabilities

- Reads the Blueprint currently open in the Blueprint Editor.
- Displays a structured JSON inspection report with graphs, nodes, pins, links, variables, components, and dependencies.
- Copies the inspection report to the system clipboard.
- On the `feature/hybrid-blueprint-transfer` development branch, creates a versioned UBI interchange package containing native Unreal graph clipboard text plus structured metadata.
- Keeps the existing project-wide `UBI.Dump` JSON report.

## Hybrid transfer direction

The transfer package combines:
- Native Unreal graph text produced by `FEdGraphUtilities::ExportNodesToText`, used as the authoritative node/pin/connection serialization.
- A versioned UBI JSON envelope containing source Blueprint metadata, graph descriptors, variables, component descriptors, dependencies, and diagnostics.

The long-term workflow supports:
- Paste as a new Blueprint asset.
- Paste/merge supported content into an existing Blueprint.

**Important:** Paste/import is not implemented yet. The current development branch only adds the package contract and initial export payload. Do not treat the JSON inspection report as an importable Blueprint.

See [Docs/HYBRID_BLUEPRINT_TRANSFER.md](Docs/HYBRID_BLUEPRINT_TRANSFER.md) for architecture, compatibility rules, phases, and test matrix.

## Requirements

- Unreal Engine 5.8
- A C++-capable Unreal project

## Install

Copy the plugin contents into a folder named `UnrealUBI` under:

`YourProject/Plugins/UnrealUBI`

Generate project files if needed, build the Editor target, enable **Unreal UBI** in the Plugins window, then restart the editor.

## Run

Open a Blueprint asset and click **UBI** in its Blueprint Editor toolbar.

The inspection window provides:
- **Copy Blueprint Text**: copies the human/machine-readable inspection JSON.
- **Copy UBI Transfer Package**: copies the hybrid interchange package (development branch).

The project-wide report can also be generated from the Output Log with:

`UBI.Dump`

Output path:

`YourProject/Saved/UBI/BlueprintReport.json`

## Current limitations

- The initial transfer exporter enumerates the graph collections currently handled by UBI: event, function, macro, and delegate signature graphs.
- Specialized and nested graph families, including AnimGraph and State Machine internals, need dedicated support.
- Component transfer currently records component names and classes, not complete template property state or all attachment metadata.
- Dependency remapping is not implemented.
- Paste as New Blueprint and Merge into Existing Blueprint are not implemented.
- Native graph text and package round-trip behavior must be compiled and tested against the target UE 5.8 installation before claiming compatibility.
