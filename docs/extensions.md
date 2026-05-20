# Extension Behavior

This document covers behavior in this repository that intentionally extends
beyond Apple's original `libxcselect`, `libxcrun`, or `xcrun` behavior.

It does not try to restate the whole public API. It only covers the additional
policy and runtime features added for non-macOS and iOS use.

## Design Rule

The extension work is meant to live beside the parity path, not replace it.

In original-source-derived files, added behavior should stay enclosed behind the
project's extension macros so the Apple-compatible path remains identifiable and
reviewable.

## 1. Config Backend

Apple's originals do not ship with this repository's INI-style config layer.
This project adds a shared config backend that can influence selected non-macOS
and compatibility behaviors.

The config layer currently drives:

- non-macOS developer root selection
- default profile, SDK, and toolchain choice
- SDK, tool, and manpath search paths
- toolchain-specific tool overrides
- SDK aliases
- rule-based argument and environment rewriting
- compatibility bundle-ID checks
- iOS direct-install policy
- `toolshim.d` search directories

For the exact syntax and precedence rules, see [config.md](config.md).

## 2. Non-macOS Developer Root Handling

Apple's original logic assumes Xcode or Command Line Tools layouts. This
repository adds a non-macOS root model in
`src/libxcselect/xcselect_platform_extensions.c`.

Key differences:

- `global:developer_root` may choose the active developer root
- legacy compatibility keys `ios:developer_dir` and `ios.developer_dir` are
  still recognized
- if nothing is configured, the default search prefers `/var/jb`, then `/`
- paths are normalized to a root that contains `usr`

This extension is used by non-macOS builds only.

## 3. Config-Driven `libxcrun` Resolution

Apple's originals do not use this repository's rule engine or config-managed
toolchain metadata.

This project adds:

- `global:default_profile`
- `global:default_sdk`
- `global:default_toolchain`
- profile-specific `sdk`, `toolchain`, `sdk_search_path`, `tool_search_path`,
  and `manpath`
- toolchain-specific `tool.<name>` overrides
- toolchain-specific appended arguments
- rule matching on profile, toolchain, SDK, and tool name
- rule applications for `exec`, prepend/append/remove arguments, and
  environment variables

These extensions are consumed in non-macOS resolution and execution paths.

## 4. `toolshim.d`

This repository adds a data-driven shim registry under:

- `/usr/share/xcselect/toolshim.d`
- `/usr/local/share/xcselect/toolshim.d`

It replaces hard-coded install-on-demand mappings and also feeds runtime alias
resolution.

The registry has two section types:

- `[provider "..."]`
  Maps one or more tool names to a provider class such as:
  - `package`
  - `xcode-only`
  - `clt-unavailable`
  - `mask`
- `[shim "..."]`
  Describes runtime behavior for a specific shim:
  - `exec`
  - `prepend_arg`
  - `append_arg`
  - `remove_arg`
  - `kind = mask`

Examples of shipped alias behavior:

- `c89 -> clang -std=iso9899:1990`
- `c99 -> clang -std=iso9899:1999`
- `gcc -> clang`
- `g++ -> clang++`
- `llvm-gcc -> clang`
- `llvm-g++ -> clang++`
- `objdump -> llvm-objdump`
- `yacc -> bison`

The alias path only applies when the requested tool name is not already
resolved directly. If a real `c89` binary exists, `xcrun c89` keeps using it.

## 5. Compatibility Keys for `libxcselect`

This project adds compatibility configuration for two `libxcselect` decisions:

- `compat:allow_any_bundles`
- `compat:developer_tool_bundle_ids`
- `compat:developer_dir_always_match`

These keys relax or extend the original bundle/path checks on non-macOS or
custom deployments. They are compatibility features, not Apple behavior.

## 6. Config-Signature Cache Invalidation

The non-macOS `libxcrun` cache does not treat config as static process-local
state. Instead, this repository fingerprints config inputs and invalidates cache
state when the relevant files change.

The current signature includes:

- `/etc/xcselect.conf`
- `/etc/xcselect.d/*.conf`
- `~/.config/xcselect.conf`
- `~/.config/xcselect.d/*.conf`
- all loaded `toolshim.d/*.conf` files

This avoids stale tool, SDK, and manpath results after config or package
changes.

## 7. iOS Install-on-Demand Receiver

Apple's install-on-demand service is not portable to this environment. This
repository provides its own `com.apple.dt.CommandLineTools.installondemand`
implementation under `src/installondemand/`.

The current implementation adds:

- origin PID and session classification
- package suggestion based on `toolshim.d`
- package-manager URL integration
- copy-command support
- Apple-style suggestion text for package, Xcode-only, unavailable, and unknown
  tool cases

The classifier walks parent processes and inspects `KERN_PROCARGS2` environment
data. The effective priority is:

- `ssh`
- `uikit`
- `wayland`
- `x11`
- `tty`
- `headless`

Only known package-backed tools are eligible for GUI prompt actions. Other
statuses stay message-only.

## 8. Direct Install Policy

Direct package installation is an extension and is disabled by default.

When `global:ios_allow_direct_install = true`:

- `UIKit` requests may expose a second-step install action
- `UIKit` install confirmation uses `LocalAuthentication`
- non-`UIKit` requests use root authentication
- requests already originating as `euid == 0` skip additional auth

Default GUI behavior remains suggestion-first:

- `Open in Package Manager`
- `Copy Command`
- `Cancel`

This is intentionally safer than blindly running `apt` from the first prompt.

## 9. X11 and Wayland Handling

The repository carries request classification support for X11 and Wayland
sessions so install-on-demand can distinguish them from `UIKit`, `ssh`, or
plain `tty` origins.

Current support is classification-oriented. Full frontend behavior for
X11/Wayland is still treated as an extension area rather than a finished parity
surface.
