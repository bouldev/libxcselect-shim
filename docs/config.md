# Configuration Reference

This document describes the repository's config backend and the currently
consumed configuration keys.

The config layer is an extension used to control non-macOS and compatibility
behavior. It does not redefine the macOS parity path guarded by platform
macros.

## File Locations

When `ENABLE_CONFIG=1`, the loader reads these files in this order:

1. `/etc/xcselect.conf`
2. `/etc/xcselect.d/*.conf`
3. `~/.config/xcselect.conf`
4. `~/.config/xcselect.d/*.conf`

Rules:

- `*.d` directories are loaded in lexical filename order
- later files override earlier files for single-valued keys
- repeated keys keep all values in load order
- if a file or directory does not exist, it is skipped

## Syntax

The syntax is INI-style:

```ini
[global]
default_sdk = iphoneos

[sdk "iphoneos"]
path = /var/jb
alias = iphoneos.internal

[toolchain "llvm-21"]
tool.cc = /usr/bin/clang

[rule "ios cc target"]
match.tool = cc
apply.append_arg = -target
apply.append_arg = arm64-apple-ios
```

Section names are normalized into internal keys like:

- `global:default_sdk`
- `sdk:iphoneos:path`
- `toolchain:llvm-21:tool.cc`
- `rule:ios cc target:apply.append_arg`

## Merge Rules

Most keys are single-valued:

- the last loaded value wins

The following keys are repeated:

- `global:toolshim_dir`
- `sdk:*:alias`
- `profile:*:manpath`
- `profile:*:sdk_search_path`
- `profile:*:tool_search_path`
- `toolchain:*:manpath`
- `toolchain:*:sdk_search_path`
- `toolchain:*:tool_search_path`
- `toolchain:*:append_arg.<tool>`
- `toolchain:*:append_arg.<tool>[<sdk>]`
- `rule:*:apply.prepend_arg`
- `rule:*:apply.append_arg`
- `rule:*:apply.remove_arg`

Repeated values are returned in load order.

## `[global]`

### `developer_root`

Selects the non-macOS developer root.

Used by:

- `xcselect_get_developer_dir_path`
- `xcselect_find_developer_contents_from_path`
- non-macOS path matching helpers

Behavior:

- normalized to a root containing `usr`
- if unset, the runtime falls back to `/var/jb`, then `/`

Example:

```ini
[global]
developer_root = /var/jb
```

### `default_profile`

Selects the default profile name when no explicit profile is already active.

If unset, the runtime uses `default`.

Example:

```ini
[global]
default_profile = default
```

### `default_sdk`

Selects the default SDK key when no SDK was explicitly chosen.

This is used by non-macOS `libxcrun` cache initialization and lookup.

Example:

```ini
[global]
default_sdk = iphoneos
```

### `default_toolchain`

Selects the default toolchain when no toolchain was explicitly chosen by
environment or profile.

Example:

```ini
[global]
default_toolchain = llvm-21
```

### `sdk_search_path`

Adds SDK search roots.

This key is repeated. Values are joined in load order.

Example:

```ini
[global]
sdk_search_path = /usr/share/SDKs
sdk_search_path = /var/jb/usr/share/SDKs
```

### `tool_search_path`

Adds tool lookup search roots.

This key is repeated. Values are joined in load order.

Example:

```ini
[global]
tool_search_path = /usr/local/bin
tool_search_path = /var/jb/usr/bin
```

### `toolshim_dir`

Adds `toolshim.d` registry directories.

This key is repeated. If it is not set at all, the built-in defaults are:

- `/usr/share/xcselect/toolshim.d`
- `/usr/local/share/xcselect/toolshim.d`

If one or more `toolshim_dir` values are configured, only the configured list
is used.

Example:

```ini
[global]
toolshim_dir = /usr/share/xcselect/toolshim.d
toolshim_dir = /usr/local/share/xcselect/toolshim.d
toolshim_dir = /opt/local/share/xcselect/toolshim.d
```

### `ios_allow_direct_install`

Controls whether `installondemand` may expose direct installation actions.

Accepted values:

- `true`
- `false`
- standard config booleans recognized by the backend

Default:

- disabled when unset

Effect:

- when `false`, GUI requests stay suggestion-first
- when `true`, GUI requests may offer a second-step install action

Example:

```ini
[global]
ios_allow_direct_install = false
```

### `manpath`

Adds global manpath entries.

This key is repeated and contributes to `xcrun --show-manpaths` and the
`MANPATH` assembled by the runtime.

### `makefiles_dir`

Sets the makefiles search root used by non-macOS `libxcrun` cache setup.

Example:

```ini
[global]
makefiles_dir = /usr/share/Makefiles
```

## `[compat]`

### `developer_tool_bundle_ids`

Semicolon-separated bundle IDs accepted as developer tools in addition to the
built-in Apple list.

Values may be full bundle identifiers.

Legacy fallback key still recognized:

- `developer_tool_bundle_ids`

Example:

```ini
[compat]
developer_tool_bundle_ids = com.torrekie.xcselect;com.example.devtool
```

### `allow_any_bundles`

If true, `xcselect_bundle_is_developer_tool` accepts any bundle identifier.

This is a compatibility escape hatch and should be used carefully.

Legacy fallback key still recognized:

- `allow_any_bundles`

### `developer_dir_always_match`

If true, developer-dir path matching is relaxed to always succeed in the
compatibility helper.

Legacy fallback key still recognized:

- `developer_dir_always_match`

## `[profile "<name>"]`

Profiles group default selection state and extra search paths.

### `sdk`

Selects the default SDK name for the profile.

### `toolchain`

Selects the default toolchain name for the profile.

### `sdk_search_path`

Repeated profile-specific SDK search paths.

### `tool_search_path`

Repeated profile-specific tool search paths.

### `manpath`

Repeated profile-specific manpaths.

Example:

```ini
[profile "default"]
sdk = iphoneos
toolchain = llvm-21
sdk_search_path = /var/jb/usr/share/SDKs
tool_search_path = /var/jb/usr/bin
manpath = /var/jb/usr/share/man
```

## `[sdk "<name>"]`

Defines SDK metadata by key.

### `path`

Absolute path to the SDK root.

### `alias`

Repeated alias names that may resolve to this SDK.

### `force_path`

Boolean.

If a lookup matched this SDK through an alias, `force_path = true` allows the
configured path to be used directly instead of continuing ordinary discovery.

Example:

```ini
[sdk "iphoneos"]
path = /var/jb
alias = iphoneos.internal
force_path = true
```

## `[toolchain "<name>"]`

Defines toolchain-local overrides.

### `tool.<name>`

Absolute path override for a named tool.

Examples:

- `tool.cc`
- `tool.cxx`
- `tool.ld`
- `tool.make`

An SDK-qualified form is also supported:

- `tool.<name>[<sdk>]`

### `sdk_search_path`

Repeated SDK search roots for this toolchain.

### `tool_search_path`

Repeated tool search roots for this toolchain.

### `manpath`

Repeated manpaths for this toolchain.

### `append_arg.<tool>`

Repeated default appended arguments for the named tool.

An SDK-qualified form is also supported:

- `append_arg.<tool>[<sdk>]`

Example:

```ini
[toolchain "llvm-21"]
tool.cc = /usr/bin/clang
tool.cxx = /usr/bin/clang++
tool_search_path = /opt/llvm-21/bin
manpath = /opt/llvm-21/share/man
append_arg.cc = -target
append_arg.cc = arm64-apple-ios
```

## `[rule "<name>"]`

Rules match the current execution context and apply runtime rewrites.

### Match Keys

- `match.profile`
- `match.toolchain`
- `match.sdk`
- `match.tool`

Current matching behavior is string/glob-oriented. SDK matching is intended for
patterns such as `iphoneos*`.

### Apply Keys

- `apply.exec`
- `apply.prepend_arg`
- `apply.append_arg`
- `apply.remove_arg`
- `apply.env.NAME`

Behavior:

- rule application is per apply field, not “merge all matching rules”
- for each apply field, the runtime selects the single best matching rule
- specificity prefers more populated match sets, and exact matches score higher
  than wildcard matches
- `apply.exec` replaces the resolved executable path
- `apply.prepend_arg` adds arguments before the original argument list
- `apply.append_arg` adds arguments after the original argument list
- `apply.remove_arg` strips matching arguments from the original list
- `apply.env.NAME` sets an environment variable for the launched tool

Example:

```ini
[rule "ios cc target"]
match.profile = default
match.toolchain = llvm-21
match.sdk = iphoneos*
match.tool = cc
apply.append_arg = -target
apply.append_arg = arm64-apple-ios
apply.prepend_arg = -isysroot
apply.prepend_arg = /var/jb
apply.remove_arg = -target
apply.env.CUSTOM_SDK = iphoneos
```

## `toolshim.d` Reference

The `toolshim.d` registry is separate from the main config files, but it is
part of the same effective configuration surface.

Search path:

- each directory from repeated `global:toolshim_dir`
- or, if that key is unset:
  - `/usr/share/xcselect/toolshim.d`
  - `/usr/local/share/xcselect/toolshim.d`

Files:

- only `*.conf` files are loaded
- files are loaded in lexical order within each directory
- later files can replace earlier membership or override data

### `[provider "<name>"]`

Supported keys:

- `kind = package | xcode-only | clt-unavailable | mask`
- `package = <apt-package-name>`
- `member = <tool-name>`

Meaning:

- `package`
  Tool is known to come from an installable package
- `xcode-only`
  Tool is considered Xcode-only in this port
- `clt-unavailable`
  Tool is recognized but not currently provided by known packages
- `mask`
  Provider is ignored

### `[shim "<tool>"]`

Supported keys:

- `kind = mask`
- `exec = <backend-tool-name>`
- `prepend_arg = <arg>`
- `append_arg = <arg>`
- `remove_arg = <arg>`

Meaning:

- `kind = mask`
  Hides that shim override entirely
- `exec`
  Alias target used when the original tool name is not directly found
- argument keys
  extra runtime transforms used along with the alias

Example:

```ini
[provider "build-essential"]
kind = package
package = build-essential
member = c89
member = c99
member = gcc
member = g++

[shim "c89"]
exec = clang
append_arg = -std=iso9899:1990
```

## Cache Invalidation

Config changes affect the non-macOS `libxcrun` cache.

The cache signature includes:

- main config files
- drop-in config files
- user config files
- loaded `toolshim.d` files

Editing, adding, or removing those files changes the effective signature and
forces refreshed lookup behavior on the next cache use.

## Shipped Example

Start from [xcselect.conf.sample](../xcselect.conf.sample) and then place local
or package-managed overrides in:

- `/etc/xcselect.d/*.conf`
- `~/.config/xcselect.d/*.conf`
- configured `toolshim_dir` paths
