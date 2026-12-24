# Unreal UBI

Unreal UBI is an Unreal Engine 5.8 editor plugin evolving into a whole-asset packaging and migration system.

## Product direction

The primary workflow is to select one or more root assets, discover their supported dependency closure, stage the complete migration set with Unreal-supported tools, and package it into one compressed, authenticated, password-encrypted .ubi archive.

The package is intended to carry complete supported asset sets, not just Blueprint graph text. Typical content includes:
- Blueprints, Blueprint interfaces and Widgets;
- Animation Blueprints, Sequences, Montages, Blend Spaces, Skeletons and related assets;
- Skeletal/Static Meshes and Physics Assets;
- Materials, Material Functions, Material Instances and Textures;
- Niagara, audio, data assets, curves, tables and other supported Unreal assets.

Engine and plugin content is tracked as a versioned requirement by default rather than blindly copied. Dynamic references, external files and unsupported asset families must be reported; they must never be silently omitted.

## Package and security direction

- Dedicated .ubi container with a versioned header and manifest.
- Unreal-native asset migration/serialization for package staging; no custom reimplementation of the uasset format.
- Compression before encryption.
- AES-256-GCM authenticated encryption and Argon2id password-based key derivation, subject to UE 5.8 implementation/provider verification.
- Chunked authenticated encryption for large packages.
- Destination preflight, explicit conflict handling, reference validation and Blueprint compilation before finalizing an import.

The container format is UBI-specific. The cryptographic algorithms are established standards, not a home-grown cipher.

## Current implementation status

- Blueprint inspection and JSON reporting exist.
- Hybrid Blueprint graph transfer and destination dependency preflight are present on development branches.
- The dependency scanner is the starting point for the whole-asset collector, but it must be compared against Unreal's own AssetTools migration dependency gathering.
- An initial UE 5.8 migration spike is implemented: it reads Content Browser selection, scans hard/soft package and management dependencies transitively, keeps non-`/Game` dependencies as external requirements, and invokes `IAssetTools::MigratePackages` into an isolated `Saved/UBI/Staging` directory.
- The spike writes a file inventory and dependency report under `Saved/UBI/Reports`. SHA-256 verification, migration callback diagnostics, automated source-to-staging matching, archive read/write, encryption, and destination import remain pending.
- The migration spike has not yet been compiled or runtime-tested in the user's local UE 5.8 project.

## Architecture

The governing architecture and implementation phases are documented in [Docs/UBI_ASSET_PACKAGE_ARCHITECTURE.md](Docs/UBI_ASSET_PACKAGE_ARCHITECTURE.md).

The earlier [hybrid Blueprint graph transfer document](Docs/HYBRID_BLUEPRINT_TRANSFER.md) remains as historical and optional graph-level transfer design; it is no longer the primary product direction.

## Requirements

- Unreal Engine 5.8 for the current development target.
- A C++-capable Unreal project.
- Editor-only plugin for the initial implementation.

## Install

Copy the plugin into YourProject/Plugins/UnrealUBI, generate project files if needed, build the Editor target, enable Unreal UBI in the Plugins window, then restart the editor.

## Safety and compatibility

No lossless or universal compatibility claim will be made without real source-to-destination tests. Missing dependencies, unsupported content, plugin requirements, collisions and version mismatches must be visible before destination mutation. Existing assets must never be overwritten without explicit user approval and a recovery plan.
