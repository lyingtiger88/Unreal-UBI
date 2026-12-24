# Unreal UBI Hybrid Blueprint Transfer Architecture

Status: Design baseline for Unreal Engine 5.8
Branch: feature/hybrid-blueprint-transfer

## Product direction

Unreal UBI evolves from a read-only Blueprint inspection utility into a Blueprint inspection and transfer tool. Existing extraction and JSON reporting remain available.

Transfer modes:
- Copy a complete Blueprint into a versioned UBI interchange package.
- Paste as a new Blueprint asset.
- Paste/merge supported content into an existing Blueprint.

Transfer format: hybrid.
- Native Unreal graph clipboard text is the authoritative payload for graph nodes and their serialized node properties/connections.
- UBI manifest metadata carries Blueprint identity, graph descriptors, variables, component/SCS descriptors, dependencies, engine/schema compatibility, and diagnostics.
- The existing inspection JSON remains a report format; it is not treated as a reconstruction source by itself.

## Core engineering rule

Never claim lossless compatibility for content that has not passed round-trip tests. Unsupported or unresolved content must be listed before mutation. No silent dropping, placeholder substitution, or partial success presented as full success.

## Package format (v1)

A UBI package is a JSON envelope with:
- format: "com.lyingtiger88.unreal-ubi"
- packageVersion: 1
- producer: plugin/version
- engineVersion: exact Unreal version that exported the package
- source: asset path, asset name, parent class path, Blueprint type
- graphs[]: graph name, graph class path, graph kind, graph flags/settings where supported, nativeText payload, optional structured inspection summary
- variables[]: pin type descriptor, default value, category, flags/metadata that can be represented safely
- components[]: SCS node identity, component class path, parent/attachment relation, template properties where safely serializable
- dependencies[]: soft object paths and resolution status
- diagnostics[]: warnings/errors and unsupported feature identifiers

Native graph text is stored as a JSON string (escaped by JSON serialization), never hand-edited or parsed as a substitute for Unreal's importer.

## Native Unreal integration

Use Unreal's editor graph serialization APIs rather than rebuilding arbitrary nodes and pins manually:
- FEdGraphUtilities::ExportNodesToText for graph node export.
- FEdGraphUtilities::ImportNodesFromText for graph node import.
- FBlueprintEditorUtils / FKismetEditorUtilities for Blueprint, graph, variable, and compile lifecycle operations.

The native node text must be validated against the destination graph class before import. Graphs must be recreated with the correct graph class and registered with the owning Blueprint using the correct graph-kind-specific API. Do not put function/macro/event graphs into arbitrary generic graph containers.

Official API references:
- https://dev.epicgames.com/documentation/unreal-engine/API/Editor/UnrealEd/FEdGraphUtilities/ImportNodesFromText?application_version=5.8
- https://dev.epicgames.com/documentation/unreal-engine/API/Editor/UnrealEd/FKismetEditorUtilities/CreateBlueprint?application_version=5.8
- https://dev.epicgames.com/documentation/unreal-engine/API/Editor/UnrealEd/Kismet2/FBlueprintEditorUtils/AddMacroGraph?application_version=5.8
- https://dev.epicgames.com/documentation/unreal-engine/API/Editor/UnrealEd/Kismet2/FBlueprintEditorUtils/AddMemberVariable?application_version=5.8

## Import pipeline

1. Read package and validate format/version/required fields.
2. Check engine compatibility and package integrity.
3. Resolve parent class, graph classes, node classes, pin subcategory objects, component classes, and asset dependencies.
4. Build a preflight report: supported, needs remapping, conflicts, unresolved, unsupported.
5. For merge mode, detect graph/name/variable/component collisions and offer deterministic policies (skip, rename, replace only when explicitly selected).
6. Create a staging Blueprint/graph set where practical and test native graph import before touching the destination.
7. Apply changes inside an editor transaction; call Modify on affected objects and use BlueprintEditorUtils notification/mark-modified APIs.
8. Reconstruct variables and graph shells before importing graph nodes that reference them.
9. Import native node text, restore graph-specific settings, repair references where supported.
10. Compile the resulting Blueprint.
11. Compare post-import structural report with the package manifest and emit a detailed result.
12. Save only after successful validation and explicit user confirmation.

If an operation fails after mutation begins, report the exact stage and provide undo/rollback guidance. Never auto-save a partially reconstructed asset.

## Compatibility and conflict policy

- Exact engine version is recorded. Cross-version imports are warnings until verified by tests.
- Parent-class mismatch blocks whole-Blueprint reconstruction.
- Missing hard dependencies block affected content; soft dependencies may be remapped.
- Existing graph/variable/component name collisions are never silently overwritten.
- Node GUIDs are not assumed globally unique across assets. Preserve only where safe; otherwise allow Unreal's importer/editor utilities to assign new GUIDs and maintain links through native serialization.
- Object paths are not assumed portable between projects. Resolve by soft path, then allow user remapping.
- Blueprint compilation success is necessary but not sufficient; structural parity checks are also required.

## Delivery phases

### Phase 0: Architecture and package contract
- Define package envelope and compatibility rules.
- Keep existing JSON report backward compatible.
- Add a dedicated interchange schema.

### Phase 1: Graph round-trip MVP
- Export a complete supported graph using native graph text.
- Import into a compatible destination graph.
- Test node classes, pin defaults, links, comments, reroute nodes, and positions.
- Add toolbar actions and clipboard/file package transport only after round-trip tests pass.

### Phase 2: Whole Blueprint clone
- Create a new Blueprint asset with matching parent class and Blueprint type.
- Recreate graph shells and graph-kind membership.
- Restore variables before importing dependent nodes.
- Restore supported SCS component hierarchy and templates.
- Compile and compare.

### Phase 3: Merge into existing Blueprint
- Preflight name/type/dependency conflicts.
- Support adding selected graphs/functions/macros, variables, and components.
- Add explicit collision policies and transaction-safe application.

### Phase 4: Advanced graph families
- AnimGraph, State Machines, nested/subgraphs, delegates, interfaces, timelines, local variables, construction script, and specialized plugin graph types.
- Each family requires dedicated tests and explicit support status.

## Initial test matrix

- Simple Event Graph: entry/event, pure and impure nodes, execution/data links.
- Function Graph: entry/return nodes, inputs/outputs, local variables.
- Macro Graph.
- Variables: primitive, object/class/struct/enum, arrays/maps/sets, reference/container flags.
- Components: root, child attachment, scene and non-scene components, template properties.
- Dependencies: engine assets, project assets, plugin assets, missing assets.
- Failure cases: unknown node class, incompatible graph class, duplicate names, missing parent class, malformed package.
- Round-trip: export -> import -> compile -> export -> structural comparison.

## Current repository baseline

At design start, main points to 59fdfa0254b71adfe84d59162160a2d0d1641d7d. The current module has one source file and an editor-only module. The current JSON exporter serializes graph nodes into descriptive JSON; it does not yet include native graph clipboard payloads and cannot reconstruct a Blueprint.

The repository Build.cs currently lacks ApplicationCore although the module calls FPlatformApplicationMisc::ClipboardCopy. Add the dependency before relying on clipboard APIs.

## Non-goals

- Do not replace Unreal's Blueprint Editor.
- Do not manually recreate arbitrary node types from the inspection JSON.
- Do not promise universal cross-version compatibility.
- Do not change unrelated plugins or projects.


## Destination dependency resolution (implementation in progress)

The transfer package dependency manifest is being expanded from a direct package list to a bounded transitive closure of hard and soft package references. Each dependency records its package path, reference kind, traversal depth, discovered asset object paths, and asset class paths.

The read-only destination preflight uses the destination Asset Registry to resolve:
- Blueprint parent class, graph classes, component classes, and variable type objects.
- Transitive package dependencies, including animation-related assets (Animation Blueprints/sequences, skeletons and poses), skeletal/static meshes, materials/textures, audio, and other asset classes.
- Missing hard dependencies as blocking errors and missing soft/unknown dependencies as warnings.

Asset Registry presence is only an availability check. It does not prove runtime compatibility, skeleton compatibility, animation retargetability, plugin version compatibility, or successful graph import. Those require dedicated compatibility checks and subsequent import/compile tests. Dependency traversal is bounded to prevent runaway scans; reaching the bound must be reported as an incomplete manifest.
