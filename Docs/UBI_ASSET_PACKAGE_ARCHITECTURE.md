# UBI Asset Package System

Status: Architecture proposal and implementation baseline
Target engine: Unreal Engine 5.8
Branch: feature/ubi-asset-package-architecture
Package extension: .ubi

## 1. Product direction

Unreal UBI is evolving from a Blueprint-only transfer utility into a whole-asset packaging and migration system.

Primary workflow:
1. Select one or more root assets. A Blueprint is a common root, not a special package format.
2. Discover their transitive dependencies.
3. Classify dependencies as packageable content, destination-provided content, external requirements, unresolved references, unsupported content, or intentionally excluded content.
4. Stage a complete migration set using Unreal-supported asset migration and serialization facilities.
5. Build one compressed, authenticated, password-encrypted .ubi archive.
6. Inspect and validate the archive in a destination project.
7. Import assets with explicit conflict handling, then rescan, resolve, compile, and verify.

The package must carry selected assets and supported project/plugin content dependencies required to reproduce them. Engine-provided and plugin-provided assets are normally recorded as requirements rather than copied blindly. Eligible plugin content may be included only through an explicit policy and where licensing and technical constraints permit it.

## 2. Non-negotiable engineering rules

- Use Unreal's own asset/package migration and serialization facilities. Do not invent a replacement serializer for uasset internals.
- Never claim complete dependency capture until tested against real projects and known dynamic-reference cases.
- Every dependency must have a disposition: included, already available, external requirement, unresolved, unsupported, or intentionally excluded.
- Missing or unsupported content must never be silently dropped.
- Successful extraction is not successful migration. Validate package registration, references, asset loading, Blueprint compilation, and applicable runtime behavior.
- Keep the existing inspection JSON report backward compatible. It remains a diagnostic/report format, not the authoritative asset archive.
- The archive format is UBI-specific; cryptographic primitives must be established, reviewed standards and platform/library implementations. Do not design a custom cipher.
- No destination asset may be overwritten without explicit user confirmation and a recoverable backup/transaction plan.

## 3. Archive model

A .ubi file is a versioned container, not merely a renamed ZIP file. Its logical contents are:

- Header: magic bytes, container version, flags, KDF identifier and parameters, salt, nonce strategy, payload length, and format capabilities.
- Encrypted payload: compressed manifest plus asset payload entries.
- Manifest: package identity, producer/plugin version, source engine version, root assets, package/object paths, dependency graph, file inventory, hashes, asset classes, plugin requirements, import hints, compatibility metadata, and diagnostics.
- Asset payload: original Unreal package files and associated sidecars produced by supported Unreal workflows. Preserve relative package paths and all required companion files, including export and bulk-data sidecars where present.
- Authentication data: authenticated-encryption tags and integrity metadata.

The exact binary layout is a versioned implementation contract and must be specified before the first reader/writer implementation. The manifest must be authenticated as part of the encrypted payload.

### Compression and encryption order

1. Build the staged migration set.
2. Generate the manifest and verify the inventory.
3. Compress the payload. Avoid recompressing already-compressed media when wasteful.
4. Encrypt and authenticate the compressed stream.
5. Write to a temporary output file, flush and close it, then atomically move it to the final path.

Recommended first cryptographic profile:
- AES-256-GCM for authenticated encryption. Unreal FAES is explicitly prohibited: Epic warns against using it for new encryption because its current implementation exposes repeated plaintext patterns and lacks authenticated encryption. A vetted AEAD provider must be verified for UE 5.8 platforms.
- Argon2id for deriving a key from a user password, with versioned and bounded parameters.
- Cryptographically secure random salt and nonce material.
- Strict parameter bounds before expensive KDF work.
- No password or derived key stored in the archive or logs.
- Authentication must complete before extracted files are trusted or imported.

Large packages require chunked authenticated encryption so the implementation does not need to hold the entire archive in memory. Each chunk must be independently authenticated and bound to archive identity, chunk index, and format version. The final format must define nonce uniqueness, ordering, truncation detection, and whole-archive completeness.

The .ubi format is proprietary at the container/manifest level; it does not use a proprietary or home-grown encryption algorithm.

## 4. Dependency discovery and classification

The existing Asset Registry dependency scanner is the starting point, not the final authority.

Discovery combines:
- Asset Registry hard/soft package references and management references.
- Unreal-supported migration dependency gathering.
- Root asset and package inspection.
- Specialized scanners for known asset families and dynamic-reference patterns where feasible.
- Explicit user-selected additional assets or folders.

Each dependency record should include:
- package name and object paths;
- asset class path(s);
- reference kind and discovery source;
- dependency depth and parent edge(s);
- package disposition;
- required/optional/editor-only/runtime-relevant status where it can be established;
- resolution status and diagnostic details.

Initial asset families include:
- Blueprints, Blueprint interfaces, macros and widgets;
- Animation Blueprints, Animation Sequences, Montages, Blend Spaces, skeletons, poses and retarget assets;
- Skeletal/Static Meshes, Physics Assets and geometry data;
- Materials, Material Instances, Material Functions and textures;
- Niagara systems, emitters and related data;
- audio assets;
- Data Assets, Data Tables, curves, enums and structs;
- level/world assets and their external actor/object data where supported;
- plugin-defined asset types.

Classification is not proof of compatibility. An Animation Blueprint and its Skeleton may both exist in the destination while still being incompatible.

### Dependency dispositions

- Included: copied into the archive.
- Already available: required package is present in the destination and accepted by preflight.
- Engine requirement: supplied by a compatible Unreal Engine installation.
- Plugin requirement: supplied by a named plugin and version/build requirement.
- External requirement: a non-package file, configuration, source asset, or runtime prerequisite that must be supplied separately.
- Unresolved: scanner could not establish a reliable destination.
- Unsupported: known content cannot yet be packaged/imported safely.
- Excluded by user: deliberately omitted with a recorded diagnostic.

Dynamic references, soft paths assembled at runtime, string-based asset loads, Primary Asset rules, Data Registry references, editor utility references, and plugin-specific runtime discovery may not appear in ordinary package dependency closure. They must be reported as coverage limitations until a scanner/test proves otherwise.

## 5. Staging and Unreal integration

Do not manually copy arbitrary files from the source Content directory as the sole discovery mechanism.

The UE 5.8 public API documents IAssetTools::MigratePackages overloads that migrate selected packages and dependencies to another folder, including an overload accepting explicit dependency and exclusion sets. FMigrationOptions exposes dependency handling and destination conflict settings. This is the leading staging candidate, but exact installed-header signatures, diagnostics, sidecar behavior, cancellation, and source immutability still require a local UE 5.8 spike before production use.

The migration API is a staging primitive, not a UBI archive writer. UBI must inventory the staged files and sidecars, then package them separately. See Docs/UE58_ASSET_PACKAGE_API_SPIKE.md for the documented signatures, open questions, and test gate.

The staging layer must:
- operate on a temporary UBI staging directory or project Content root;
- preserve package-relative paths;
- include all package sidecar/bulk-data files generated by Unreal;
- produce a deterministic inventory;
- reject path traversal, symlinks/reparse points escaping staging, duplicate archive paths, and unexpected files;
- never modify or move source assets;
- clean temporary data only after successful archive creation or explicit cancellation.

Engine and plugin content handling must be policy-driven. Record exact engine/plugin identifiers and versions. Do not bundle engine content by default; do not assume plugin content can legally or technically be redistributed.

## 6. Destination inspection and import

Destination workflow:
1. Select a .ubi archive.
2. Validate public header and format version; enforce safe KDF parameter limits.
3. Request password and authenticate/decrypt into a private temporary directory.
4. Validate manifest schema, file inventory, hashes, paths, sizes, and archive completeness.
5. Compare source and destination Engine versions and plugin requirements.
6. Resolve dependencies and classify conflicts.
7. Show a preflight report before any destination mutation.
8. Import into a staging Content location or a transaction-controlled destination.
9. Rescan Asset Registry and load/resolve imported packages.
10. Validate references and asset-specific compatibility.
11. Compile Blueprints and run available validation checks.
12. Commit/save only after successful validation and explicit confirmation; otherwise roll back or retain an isolated staging result for inspection.

### Conflict policies

Name/path collisions must be presented explicitly:
- Skip existing asset.
- Rename imported asset, only through Unreal-aware rename/reference repair. Never change filenames alone.
- Replace existing asset, requiring explicit confirmation and recoverable backup.
- Cancel import.

A conflict policy may be selected per asset or per conflict group. No implicit overwrite.

### Compatibility checks

At minimum:
- Engine version and package version compatibility.
- Required plugins and versions.
- Parent classes and Blueprint-generated class dependencies.
- Asset class availability.
- Animation/Skeleton compatibility and retargeting requirements.
- Material/shader feature and platform limitations where detectable.
- World/level and external actor support status.
- Soft references and dynamic-reference diagnostics.
- Blueprint compile and structural verification.

Asset Registry presence alone is insufficient to certify any of these.

## 7. Security and archive safety

- Authenticate encrypted content before trusting the manifest or writing imported files.
- Extract only beneath a newly created, canonicalized temporary root.
- Reject absolute paths, drive prefixes, UNC paths, parent traversal, duplicate normalized paths, alternate-stream paths, and reparse-point escapes.
- Enforce limits for archive size, entry count, individual file size, total uncompressed size, compression ratio, manifest size, and KDF parameters.
- Prevent decompression bombs and resource-exhaustion attacks.
- Do not log passwords, key material, or decrypted content.
- Use temporary files and atomic finalization; do not leave a partially written final archive.
- Test corrupted headers, wrong passwords, modified ciphertext, truncated chunks, reordered chunks, duplicated chunks, malformed manifests, and malicious paths.

## 8. Proposed logical components

Keep the plugin editor-only for the initial product unless a concrete runtime use case requires a runtime module.

- UBI.Dependency: dependency discovery, graph construction, classification and coverage diagnostics.
- UBI.Staging: Unreal AssetTools integration and staging inventory.
- UBI.Manifest: schema, versioning, serialization and compatibility metadata.
- UBI.Archive: container reader/writer, compression, chunking and file inventory.
- UBI.Crypto: key derivation, authenticated encryption and secure random provider abstraction.
- UBI.Preflight: destination environment, plugin, dependency and conflict analysis.
- UBI.Import: controlled extraction, asset registration, reference repair and rollback.
- UBI.Validation: load checks, Blueprint compilation, asset-family validators and reports.
- UBI.UI: export/import workflows, progress, cancellation and diagnostics.

These are logical boundaries first; avoid creating many modules until dependency and build requirements justify them.

## 9. Delivery phases

### Phase A — Architecture and format contract
- Adopt this asset-package direction.
- Define manifest schema and archive binary header/chunk contract.
- Define dependency dispositions and import safety rules.
- Keep legacy Blueprint graph transfer as a separate optional feature.

### Phase B — Dependency and migration spike
- Verify UE 5.8 AssetTools migration APIs from local headers.
- Build a test matrix with Blueprint, animation, mesh, material, texture, audio, data, plugin and world assets.
- Compare Asset Registry closure with Unreal migration's gathered file set.
- Record misses and duplicate/over-inclusive dependencies.
- No encryption or destination mutation yet.

### Phase C — Unencrypted archive prototype
- Create a deterministic staging inventory.
- Write/read a versioned .ubi container with manifest, compression and integrity hashes.
- Test large files and all package sidecars.
- Round-trip archive contents byte-for-byte before import.

### Phase D — Encrypted archive
- Implement bounded Argon2id key derivation and chunked AES-256-GCM.
- Add wrong-password, tamper, truncation, reordering and resource-limit tests.
- Keep key material out of logs and persistent storage.

### Phase E — Destination preflight and safe import
- Decrypt to isolated staging.
- Validate engine/plugin requirements, dependencies and collisions.
- Import with explicit conflict policy and rollback.
- Rescan, load and verify all packages.

### Phase F — Asset-family compatibility and Blueprint validation
- Add animation/skeleton, mesh/physics, material, Niagara, audio, world and plugin-specific checks.
- Compile Blueprints and compare structural reports.
- Report unsupported content precisely.

### Phase G — Production hardening
- Performance and memory profiling with large archives.
- Cancellation and crash recovery.
- Format migration tests across UBI versions.
- UE version compatibility matrix.
- Security review and user-facing documentation.

## 10. Required test projects and acceptance criteria

Use isolated source and destination test projects. Never use a user's production project as the first import target.

Acceptance requires:
- Export does not modify source assets.
- Dependency manifest accounts for every discovered package and every excluded/unresolved dependency.
- Archive inventory exactly matches staged payload inventory.
- Archive round-trip reproduces every staged file byte-for-byte.
- Wrong password and any ciphertext modification fail authentication.
- Unsafe archive paths are rejected.
- Destination import never silently overwrites.
- Imported assets are discoverable and loadable.
- Blueprint compilation succeeds for supported cases.
- Animation/Skeleton compatibility is validated, not inferred from existence.
- Unsupported cases are reported rather than claimed as successful.
- Large-package tests prove bounded memory behavior.

## 11. Relationship to existing work

- Existing Blueprint inspection JSON remains available as a diagnostic report.
- Hybrid native graph clipboard work remains an optional graph-level transfer feature, not the primary whole-asset transport.
- Dependency-resolution preflight is retained as the initial scanner implementation and must be evaluated against Unreal's migration dependency gathering.
- Existing PRs remain unmerged until their code is reconciled with this architecture and passes local UE 5.8 build and runtime tests.
- Docs/HYBRID_BLUEPRINT_TRANSFER.md is historical/graph-transfer documentation. This document governs the new whole-asset package direction.


## 12. UE 5.8 local header verification update

The installed UE 5.8 headers have now been inspected locally. The following are confirmed by the user's installation:

- `IAssetTools::MigratePackages` exposes the overload accepting explicit `AllDependenciesToMigrate` and `ExcludedDependencies` sets.
- `IAssetTools::BuildMigrateDependencies` is available for Unreal's own migration dependency calculation.
- `FMigrationOptions` supports `Skip`, `Overwrite`, and `Cancel`; its constructor defaults to `Skip`. UBI must keep its own explicit conflict workflow and must not expose implicit overwrite.
- `IAssetTools::GetOnPackageMigration()` returns the `UE::AssetTools::FOnPackageMigration` multicast delegate, whose callback receives `FPackageMigrationContext&`.
- The delegate declaration notes that migration callbacks are only emitted when `AssetTools.UseNewPackageMigration` is enabled. The spike must detect/record this setting and must not assume callbacks will occur.
- During the callback, UBI may read the current migration step, migrated package records, destination filenames, and Unreal-filtered excluded dependencies. The context is non-copyable and must not be retained beyond the callback; copy required scalar/string data immediately.
- The inspected public context header does not expose getters for its private success, warning, or error message arrays. The `Add...` methods are write-side notification methods, not message readers. UBI must not claim it can retrieve those message arrays through this public context API.

The installed headers confirm API availability, not runtime behavior. The next gate remains an isolated editor-only spike that compiles against this exact engine and records callback behavior, produced files, source immutability, cancellation, and sidecars.

## 13. Mandatory SHA-256 file-integrity acceptance

SHA-256 is the required file-level integrity criterion for every package round-trip test. All hashing and comparison runs locally on the user's machine; large asset files are not to be uploaded for review.

For each staged payload file, record and compare:

1. Source/staging input SHA-256.
2. Staged inventory SHA-256.
3. Archive-extracted file SHA-256.
4. Destination file SHA-256 after import, where applicable.

The report must include the normalized relative filename, byte size, each available hash, and one result status. It must summarize matched, mismatched, missing, and unexpected/extra files. Any mismatch, missing file, or unexpected file fails byte-integrity acceptance.

For an encrypted archive, the ciphertext/container hash is a separate archive-integrity value; it is not a substitute for hashing the plaintext payload files after authenticated extraction.

SHA-256 equality proves byte-for-byte identity only. It does not prove that Unreal can load an asset, resolve references, compile a Blueprint, or execute it correctly. Those remain separate compatibility and runtime validation gates.
