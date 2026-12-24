# UE 5.8 Asset Package API Spike

Status: Documentation research completed; local header/build verification pending
Target: Unreal Engine 5.8
Branch: feature/ubi-asset-package-architecture

## Confirmed public API surface

### AssetTools migration

Epic's UE 5.8 API reference documents these IAssetTools::MigratePackages overloads in IAssetTools.h:

- MigratePackages(const TArray<FName>& PackageNamesToMigrate) const
- MigratePackages(const TArray<FName>& PackageNamesToMigrate, const FString& DestinationPath, const FMigrationOptions& Options) const
- MigratePackages(const TArray<FName>& PackageNamesToMigrate, const FString& DestinationPath, TSet<FName> AllDependenciesToMigrate, TSet<FName> ExcludedDependencies, const FMigrationOptions& Options) const

The latter overload is especially relevant because UBI can supply a preflight-reviewed dependency set and explicit exclusions. This must be tested against the installed 5.8 headers and actual behavior before choosing the final call path.

FMigrationOptions is declared in IAssetTools.h and exposes:
- AssetConflict: destination conflict policy.
- bIgnoreDependencies: migrate only explicitly selected assets when true.
- bPrompt: prompt for confirmation; documented as always false through scripting.
- OrphanFolder: destination for assets without a corresponding content folder.

The migration API is a staging primitive, not a UBI archive writer. UBI must inventory the resulting files and sidecars, then package them separately. Verify whether the API returns enough diagnostics for a reliable inventory; if not, use migration context/log capture and post-migration filesystem/Asset Registry verification.

Relevant API references:
- https://dev.epicgames.com/documentation/unreal-engine/API/Developer/AssetTools/IAssetTools/MigratePackages?application_version=5.8
- https://dev.epicgames.com/documentation/unreal-engine/API/Developer/AssetTools/FMigrationOptions?application_version=5.8
- https://dev.epicgames.com/documentation/unreal-engine/API/Developer/AssetTools/FAssetToolsModule?application_version=5.8

### Migration context

FPackageMigrationContext is documented in PackageMigrationContext.h. It tracks migration package data, excluded dependencies, moved packages, error messages, warning messages, and successful migration messages. Its public getters include GetExcludedDependencies() and GetMigrationPackagesData().

This context may be useful for auditing migration outcomes, but the public API reference does not establish that the normal MigratePackages entry point exposes a context object to plugin callers. Inspect the installed 5.8 implementation before depending on it.

Reference:
- https://dev.epicgames.com/documentation/unreal-engine/API/Developer/AssetTools/FPackageMigrationContext?application_version=5.8

## Compression notes

UE 5.8 exposes FArchive::SerializeCompressedNew and archive compression helpers. The API documentation says the no-argument-format overload uses Oodle for new data and Zlib for legacy reads. The explicit overload accepts codec names and flags.

UBI should not let a moving engine default silently define the long-term .ubi format. The archive header must identify a stable codec/version and readers must reject unsupported codecs. A separate well-supported streaming compression library may be preferable after license, platform, and packaging review.

References:
- https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Core/FArchive/SerializeCompressedNew?application_version=5.8
- https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Core/FCompressedBuffer/Load?application_version=5.8

## Critical cryptography finding

Do not use Unreal FAES for the new archive.

Epic's UE 5.8 FAES documentation explicitly warns that its current block-by-block implementation exposes repeated plaintext patterns and says not to use it for new encryption. It recommends authenticated encryption such as AES-GCM instead.

Therefore:
- FAES is prohibited for UBI archive encryption.
- The architecture's AES-256-GCM requirement remains.
- A supported AEAD provider must be identified and verified for UE 5.8 target platforms.
- Argon2id provider availability, licensing, static/dynamic linking, packaging and maintenance must be checked separately.
- Do not silently substitute unauthenticated AES or a different KDF.
- If a vetted provider cannot be shipped reliably, pause the encrypted archive implementation rather than weakening the security model.

Reference:
- https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Core/FAES?application_version=5.8

## Required local verification

On the user's UE 5.8 installation, inspect:

- Engine/Source/Developer/AssetTools/Public/IAssetTools.h
- Engine/Source/Developer/AssetTools/Public/AssetToolsModule.h
- Engine/Source/Developer/AssetTools/Public/PackageMigrationContext.h
- Engine/Source/Runtime/Core/Public/Misc/AES.h
- Engine/Source/Runtime/Core/Public/Serialization/Archive.h

Then create a small editor-only migration spike that:
1. Takes one selected test asset and its dependencies.
2. Calls the verified UE 5.8 migration API into an isolated temporary Content directory.
3. Captures the exact files produced, including package sidecars.
4. Compares Asset Registry dependencies with migrated packages/files.
5. Verifies that source assets remain unchanged.
6. Reports missing, excluded, and unexpected files.

No encryption, destination import, or production project mutation belongs in this spike.

## Decision gate

Do not implement the final staging service until:
- The installed UE 5.8 signatures compile.
- Migration behavior is observed with a Blueprint plus Animation Blueprint, Skeleton, Skeletal Mesh, Material, Texture, and at least one plugin asset.
- The output inventory is complete and deterministic.
- Failure and cancellation behavior is understood.


## Local UE 5.8 header verification result

The user inspected the installed headers under `D:\GameDev\UE_5.8`. The following signatures and declarations are confirmed:

- `IAssetTools::MigratePackages(PackageNames, DestinationPath, AllDependenciesToMigrate, ExcludedDependencies, Options)`.
- `IAssetTools::BuildMigrateDependencies(...)`.
- `IAssetTools::GetOnPackageMigration()`, returning `UE::AssetTools::FOnPackageMigration&`.
- The delegate callback receives `UE::AssetTools::FPackageMigrationContext&`.
- `FPackageMigrationContext` exposes `GetCurrentStep()`, `GetMigrationPackagesData()`, and `GetExcludedDependencies()`. Each migration package record exposes original package name, instanced package name, destination filename, and the instanced package pointer.
- The context is non-copyable. UBI must copy required data during the callback and must not retain its reference.
- The delegate comment states it is emitted only when `AssetTools.UseNewPackageMigration` is enabled.
- The context's success/warning/error message arrays are private. Public `AddSucessfullMigrationMessage`, `AddWarningMigrationMessage`, and `AddErrorMigrationMessage` methods add messages; they do not expose getters. Do not rely on them to read Unreal's internal message arrays.
- `FMigrationOptions` defaults to `EAssetMigrationConflict::Skip`; the native enum supports `Skip`, `Overwrite`, and `Cancel`. UBI's Rename policy must be implemented separately with Unreal-aware rename/reference repair.

This closes the header-existence question but not the runtime proof. A local compile and isolated migration test are still required.

## Mandatory SHA-256 round-trip report

SHA-256 is the required local file-integrity criterion. Do not request or upload large asset files. The test utility must hash locally and emit a machine-readable report with relative path, byte size, source/staging hash, archive-extracted hash, destination hash when applicable, and status.

Acceptance requires exact hash equality for every expected file and explicit counts for matched, mismatched, missing, and extra files. Any mismatch, missing file, or extra file fails byte-integrity acceptance. The encrypted container/ciphertext hash must be reported separately from plaintext payload hashes.

Hash equality proves byte identity, not Unreal compatibility. Asset loading, reference resolution, Blueprint compilation, and runtime validation remain independent checks.
