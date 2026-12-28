# MemLLVM

[简体中文](readme_zh.md) · [Architecture review](docs/architecture.md) · [Compatibility and test evidence](COMPATIBILITY.md) · [Third-party notices](THIRD_PARTY_NOTICES.md)

MemLLVM is a Windows x64 compiler toolchain research project exploring LLVM optimization across translation units, position-independent flat binaries and freestanding C/C++ runtimes. The 1.x design uses a plugin per translation unit. The 2.0 driver integrates ThinLTO so that compiler analysis can take other translation units into account.

> This repository and its history include in-memory execution components and high-risk examples. Keep unreviewed programs and historical releases off your development machine. The offline checks below use text fixtures and do not run project binaries.

## Project structure and limits

| Directory | Responsibility |
| --- | --- |
| `MemLLVM/` | LLVM analysis and compiler transformations. |
| `ltl/` | Freestanding runtime, including object lifetime, exceptions, concurrency and standard library dependencies. |
| `vs/` | Visual Studio project settings and templates. |
| `examples/`, `tests/` | Example workloads, legacy regression plans and isolated tests. Examples include graphics, simulation and databases. |
| `checks/`, `docs/` | Module boundaries, configuration checks, historical inventory and local artifact verification. |

The public CMake presets are `x64-debug` and `x64-release`, both for Windows x64. Earlier documentation describes LLVM 22 and lists limitations involving entry arguments, module paths and process lifetime. Available results do not establish full conformance to any C++ standard.

## Building a 32-bit Windows application

Create a project from the updated console or GUI template. In Visual Studio Configuration Manager, set the **project platform** to `Win32` (usually mapped to the `x86` solution platform) and choose `Debug` or `Release`. From a Developer Command Prompt, you can also run `msbuild MyApp.vcxproj /p:Platform=Win32 /p:Configuration=Release` with your project filename.

`Win32` uses Visual Studio's default MSVC toolset and the Windows SDK to build a standard x86 `.exe`. Install the Desktop development with C++ workload for these tools. This configuration skips the MemLLVM build rules and produces no `.bin`. Updating templates leaves existing projects and installed templates of the same name unchanged.

## Changes to your machine

| Entry point | Scope |
| --- | --- |
| `setup_env.bat` | Registers the per-user `MEMLLVM_DIR` only when unset. Stores ownership in `DirectoryOwnerV1` under `HKCU\Software\MemLLVM`. Even an identical pre-existing value stays unowned. |
| `uninstall.bat` | Removes only an unchanged registration owned by this directory. Leaves older installations, manual edits, other SDKs, caches and templates alone. |
| `vs/install_vs_templates.bat` | Manages templates separately. Preserves existing files and removes only templates whose locations and contents match their receipts. |
| `update.bat` | Accepts only an extracted SDK outside any Git working tree. Requires confirmation by default. `-Force` skips only the prompt. |

These scripts leave the user's `PATH` and `LLVMInstallDir` untouched. All entry points support `-Help` and `-WhatIf`. The template preview lists planned changes. The update preview checks the local directory without contacting a server. Registration and removal stop if the directory setting or its ownership record has an unexpected registry type.

Updates check the SHA-256 digest, archive paths and SDK layout. Before replacing a file, the updater moves the original into a sibling `MemLLVM-backup-<id>` directory. Its `plan.json` lists relative paths and whether they existed. Files absent from the package stay in place. On failure the updater reverses the operations. On success it retains the backup for reviewing local changes. After a power loss or incomplete rollback, preserve the backup, restore any remaining originals to their listed paths and review newly added files individually. A matching checksum only establishes agreement with the manifest.

## Verification

From the source checkout, use Git, Node.js 22 and either Windows PowerShell 5.1 or PowerShell 7. The checks require no dependency downloads.

```powershell
git diff --check
node checks/artifacts.mjs
node --test "checks/*.test.mjs"
./tests/safety/Run.ps1
```

The runner uses the current PowerShell edition by default and starts each suite in a separate process. When both editions are installed, use `./tests/safety/Run.ps1 -Both` to match CI.

The `repository-checks` job verifies module boundaries, documentation, indexed objects, local copies, reporting and isolated script behavior. Pull requests also compare commit dates. Example builds and legacy regressions run only on pushes to `main` or `master`. Commit dates cannot establish build provenance. Release success does not establish regression results.

The legacy C/C++ plan has 27 numbered cases. It schedules runtime checks for 26, skips interactive execution for build-only case 13 and schedules two runs each for cases 18 and 19. See [test evidence](COMPATIBILITY.md).

## Acknowledgements and licensing

Thanks to the contributors to LLVM/Clang, VC-LTL, Dear ImGui, Box2D, DOOM, SQLite and the other projects represented here. Earlier documentation referred to MIT. The baseline snapshot lacks a root license file. The scope of the project's license and the terms for redistributing third-party assets still need verification. See the [third-party notices](THIRD_PARTY_NOTICES.md).
