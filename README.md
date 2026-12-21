# Unreal UBI

A deliberately small, editor-only Unreal Engine plugin for inspecting Blueprint assets.

## Current scope

- Finds Blueprint assets registered in the current project (including plugin content).
- Extracts Blueprint parent class, variables and Simple Construction Script component declarations.
- Extracts graph names, node classes/titles/GUIDs, pin metadata, defaults and pin links.
- Writes a machine-readable JSON report.

## Requirements

- Unreal Engine 5.8
- A C++-capable Unreal project

## Install

Copy the plugin contents into a folder named `UnrealUBI` under:

`YourProject/Plugins/UnrealUBI`

The plugin descriptor is `UnrealUBI.uplugin`. Rename it to `UnrealUBI.uplugin` when installing, so the descriptor name matches the plugin/module name.

Generate project files if needed, build the Editor target, then enable **Unreal UBI** in the Plugins window and restart the editor.

## Run

Open **Window > Developer Tools > Output Log** (or the Output Log panel), enter:

`UBI.Dump`

The report is written to:

`YourProject/Saved/UBI/BlueprintReport.json`

The scanner is read-only. It loads Blueprint assets for inspection and does not modify or save them.

## Limitations in this first utility build

- This is a structural export, not a natural-language explanation of Blueprint behavior.
- Animation state machines, animation graph nodes, nested graphs and inherited component details may need additional specialized extraction.
- Asset references are represented through Blueprint graph pins only where the reference is exposed by pin metadata; a later pass can add explicit dependency enumeration.
- Compile and runtime verification must be performed against the target installed Unreal Engine version.