# UE 5.8 Migration Spike Test

## Purpose

Validate the first whole-asset migration path in an isolated Unreal project before adding archive creation or encryption.

## Current spike behavior

- Reads selected assets from the Content Browser.
- Accepts root assets under `/Game/` and mounted plugin content roots (for example `/GASPALS/`). `/Engine/` and `/Script/` are not accepted as content roots.
- Walks hard package, soft package, hard management, and soft management dependencies transitively through Asset Registry, but only recurses into `/Game/` and the selected plugin mount(s). External Engine/other-plugin mounts are recorded without recursively scanning their entire graphs.
- Adds `/Game/` dependencies and dependencies under the selected root plugin mount(s) to the explicit migration set. This includes project-content dependencies referenced by a plugin root, and same-plugin dependencies referenced by that root.
- Records dependencies from other plugin mounts, Engine content, and native script packages as external requirements.
- Stops before migration if the 10,000-package safety limit is reached.
- Calls the UE 5.8 `IAssetTools::MigratePackages` overload with explicit dependency and exclusion sets.
- Uses a unique staging directory under `Saved/UBI/Staging/<run-id>/Content`.
- Writes a text inventory and dependency report under `Saved/UBI/Reports`.

## Run

1. Use a disposable UE 5.8 test project. Do not run this test in a production project.
2. Build the Editor target with the Unreal UBI plugin enabled.
3. Open the Content Browser and select one or more representative `/Game/` or plugin Content assets. The selected asset's mount root determines which same-plugin dependencies are included.
4. Open the Output Log and execute:

   ```text
   UBI.MigrateSelection
   ```

5. Inspect the generated staging directory and the matching `MigrationSpike-<run-id>.txt` report.

## Representative test graph

Use a Blueprint that references as many of these as are available in the test project:

- Animation Blueprint, Animation Sequence, Montage, Blend Space, Skeleton;
- Skeletal Mesh and Physics Asset;
- Material, Material Instance, Texture;
- Widget or Data Asset;
- when testing a plugin root, at least one dependency from the same plugin mount and one from a different plugin mount if available, to confirm same-mount inclusion and external-requirement reporting.

Run a second test with a non-Blueprint root asset to confirm the workflow is not Blueprint-only.

## Acceptance checks for this spike

- The report lists every selected root package.
- Project dependency count and external requirement count are non-zero when the graph contains them.
- Staging contains files and the report lists their paths and sizes.
- The source project's original assets remain unchanged.
- Missing or empty staging is treated as a failed test, not as success.

## Known limitations

- The current implementation is an initial spike, not a complete migration subsystem.
- Asset Registry dependency discovery cannot detect every runtime-generated soft path, string-based load, external file, or custom plugin rule.
- Migration callback diagnostics are not yet captured.
- The report currently inventories file paths and sizes; SHA-256 source-to-staging verification is not implemented yet.
- File presence does not prove that the migrated assets load, that references resolve, or that Blueprints compile.
- Archive format, compression, encryption, safe destination import, conflict resolution, rollback, and runtime validation are not implemented by this spike.

Do not describe this spike as lossless or fully compatible until the later hash, load, reference, compile, and round-trip tests pass.
