# non-macOS port plan

This project currently mirrors macOS 13 `libxcselect.dylib` behavior closely.
Porting it to non-macOS systems should not start by scattering Linux or BSD
special cases through the Apple-compatible codepaths. The right shape is:

- keep the current Apple-compatible API surface
- split policy and filesystem layout discovery behind a backend interface
- preserve macOS-compat behavior on Apple hosts
- add a non-macOS backend that provides equivalent outcomes, not fake Xcode semantics

## constraints

The current code assumes all of these:

- `Xcode.app/Contents/Developer` or `CommandLineTools`
- `DEVELOPER_DIR` as the primary override
- `usr/lib/libxcrun.dylib` or `usr/bin/xcrun` below the selected developer dir
- macOS SDK naming such as `MacOSX14.sdk`
- Xcode toolchain layout like `Toolchains/XcodeDefault.xctoolchain`
- install-request behavior backed by CoreFoundation and `os_log`

None of those are portable defaults.

## goals

On non-macOS, the library should answer these questions:

- what is the active developer/toolchain root
- where are SDK/sysroot directories for the current host
- how should tools be resolved and executed
- which manpaths should be exposed for a chosen SDK/toolchain
- how should multiple installed toolchain versions be selected

The port should avoid pretending that Linux or BSD systems are mini-Xcode trees.

## backend split

Introduce a backend layer, for example:

- `backend_current()`
- `backend_get_active_root(...)`
- `backend_find_root_from_path(...)`
- `backend_root_matches_path(...)`
- `backend_host_sdk_path(...)`
- `backend_get_manpaths(...)`
- `backend_resolve_tool(...)`
- `backend_trigger_install_request(...)`

Recommended implementations:

- `backend_macos.c`
  - current Apple-compatible logic
- `backend_unix.c`
  - generic BSD/Linux logic
- optional later:
  - `backend_debian.c`
  - `backend_freebsd.c`
  - `backend_nixos.c`

The exported `xcselect_*` functions stay stable and become thin wrappers over the selected backend.

## environment model

`DEVELOPER_DIR` is Apple-specific. On non-macOS, support a layered model:

- explicit override:
  - `DEVELOPER_DIR`
  - `XCSELECT_ROOT`
- toolchain selector:
  - `TOOLCHAINS`
  - `XCSELECT_TOOLCHAIN`
- sysroot/sdk selector:
  - `SDKROOT`
  - `XCSELECT_SYSROOT`
- search path override:
  - `XCSELECT_SEARCH_PATHS`

Rule:

- on macOS, keep Apple precedence exactly
- on non-macOS, prefer `XCSELECT_*`, then accept Apple names as compatibility aliases

## root discovery on non-macOS

Do not hardcode one filesystem layout.

Instead define a root as a directory that may contain some combination of:

- `bin/`
- `usr/bin/`
- `lib/`
- `usr/lib/`
- `share/man/`
- `sysroot/`
- `sdk/`
- `sdks/`
- `toolchains/`
- `lib/clang/<ver>/`
- cross prefixes like `<triple>/bin/`

Search order should be:

1. explicit env override
2. config file entries
3. distro-specific canonical paths
4. tool discovery from `PATH`

Canonical search candidates should include:

- Debian/Ubuntu style
  - `/usr`
  - `/usr/local`
  - `/opt`
  - `/opt/<vendor>`
  - `/usr/lib/llvm-*`
  - `/usr/lib/gcc/*/*`
  - `/usr/<triple>`
- BSD style
  - `/usr`
  - `/usr/local`
  - `/opt`
  - `/usr/local/llvm*`

Important:

- on non-macOS, “developer dir” should become a logical root, not necessarily a single vendor bundle
- the backend may return `/usr` as the active root when that is the correct system toolchain root

## multiple toolchain versions

This is the main new problem and should be first-class.

Represent an installed toolchain as metadata:

- identifier
  - `clang-18`
  - `llvm-17`
  - `gcc-14`
  - `cross-aarch64-linux-gnu-gcc-13`
- version
- target triple(s)
- root path
- tool directories
- sysroot/sdk directories
- manpaths
- priority/source
  - env
  - config
  - distro default
  - autodetected

Selection policy on non-macOS should be deterministic:

1. exact env-selected toolchain id
2. config-selected default toolchain
3. highest-priority matching host toolchain
4. highest version available for host

If multiple equal candidates remain:

- prefer Clang/LLVM if the requested tool is Clang-family
- prefer GCC if the requested tool is GCC-family
- otherwise fail with an explicit ambiguity error instead of guessing

## SDK/sysroot model

On macOS, `xcselect_host_sdk_path` returns a macOS SDK path.
On non-macOS, the equivalent concept is a sysroot or SDK-like root.

Suggested behavior:

- if a configured or discovered sysroot exists for the host, return that
- otherwise, for native host builds:
  - return `/` only if the backend explicitly chooses to model the host rootfs as the sysroot
  - otherwise return `ENOENT`

Do not reuse macOS naming heuristics like `MacOSX10.*.sdk`.

Instead discover candidates from:

- explicit env/config sysroot
- known sysroot dirs under toolchain roots
- compiler-reported sysroot if cheap and stable enough to query

Version matching on non-macOS should use backend-native metadata:

- distro release
- compiler target triple
- sysroot naming convention
- explicit config labels

## xcrun behavior on non-macOS

`xcselect_invoke_xcrun` cannot depend on `libxcrun.dylib`.

Split it conceptually into:

- resolve active backend/toolchain
- resolve requested tool path
- exec tool or return precise diagnostic

Non-macOS backend should support:

- direct tool lookup under selected toolchain root(s)
- fallback to `PATH`
- optional triple-prefixed tool lookup
  - `aarch64-linux-gnu-gcc`
  - `x86_64-linux-gnu-ld`
- compatibility aliases
  - `cc -> clang or gcc`
  - `c++ -> clang++ or g++`

Recommended next internal API:

- `backend_resolve_tool(const char *tool_name, bool require_xcode, struct xcselect_tool_resolution *out)`

Where `out` contains:

- executable path
- selected toolchain id
- selected sysroot
- diagnostic class for failure

## manpaths on non-macOS

Current behavior assumes Xcode and platform manpaths.
On non-macOS, derive them from the selected root/toolchain/sysroot.

Candidate manpath order:

- selected sysroot manpath
- selected toolchain manpath
- selected root `usr/share/man`
- selected root `share/man`

Do not synthesize Xcode-specific paths outside the macOS backend.

## install request behavior

`xcselect_trigger_install_request` is not portable.

For non-macOS backend:

- default implementation should return false
- optional distro integrations can be added later:
  - `apt`
  - `dnf`
  - `pkg`
  - `zypper`

But that should be a separate opt-in policy layer, not part of core discovery.

## config redesign

The old config knobs should not be restored directly.
Non-macOS needs structured configuration.

Recommended config concepts:

- search roots
- default active root
- named toolchains
- named sysroots
- selection preferences
- alias rules

Example keys:

- `roots=/usr;/usr/local;/opt/toolchains`
- `default_toolchain=clang-18`
- `toolchain.clang-18.root=/usr/lib/llvm-18`
- `toolchain.gcc-14.root=/usr`
- `sysroot.host=/`
- `alias.cc=clang`

## implementation sequence

1. backend split without behavior change
   - move current Apple logic behind `backend_macos`
2. internal metadata model
   - toolchain
   - sysroot
   - active root
3. generic unix discovery backend
   - env/config driven
   - no distro-specific package manager logic yet
4. non-macOS `xcselect_host_sdk_path`
   - sysroot selection
5. non-macOS `xcselect_invoke_xcrun`
   - tool resolution and exec
6. manpath generation
7. config redesign
8. optional distro adapters

## testing plan

The same comparison style used against macOS system `libxcselect` should become backend tests on non-macOS.

Test layers:

- pure unit tests
  - root classification
  - toolchain selection
  - sysroot selection
- fixture-based integration tests
  - fake Debian layout
  - fake BSD layout
  - multiple installed versions
  - triple-prefixed cross toolchains
- subprocess tests
  - `xcselect_invoke_xcrun` stderr and exit behavior

Fixture directories should model:

- `/usr/bin/clang`, `/usr/bin/gcc`
- `/usr/lib/llvm-18/bin/clang`
- `/opt/toolchains/gcc-14/bin/gcc`
- sysroots under `sysroot/` or `sdks/`
- manpages under `share/man`

## recommended first code changes

- add `src/libxcselect/backend.h`
- add `src/libxcselect/backend_macos.c`
- move current exported implementations to call backend helpers
- keep exact macOS behavior while this refactor lands
- only then add `backend_unix.c`

This keeps the Apple-compat layer stable while making the non-macOS port tractable.
