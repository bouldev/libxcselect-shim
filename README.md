# libxcselect-shim

`libxcselect-shim` provides open implementations of the developer-directory and
tool lookup pieces normally supplied by Xcode and Command Line Tools.

It aims to behave like Apple's libraries where that behavior matters, while also
making the same workflow usable on systems that do not have an Xcode-style
developer directory.

The practical goal is simple: commands such as `xcrun`, compiler shims, SDK
lookups, and manpath discovery should keep working in a predictable way, whether
the tools came from Xcode, Command Line Tools, or packages on an iOS/rootless
environment.

## What It Includes

The tree currently includes:

- `libxcselect` and `libxcrun` replacements
- `xcrun`-style tool resolution
- configurable SDK, toolchain, and manpath discovery for non-macOS targets
- a package-aware shim registry for tools such as `cc`, `gcc`, `c89`,
  `objdump`, `make`, and `yacc`
- an iOS install-on-demand receiver that can suggest the package needed for a
  missing developer tool

## Building for a prefix

Set `PREFIX` and `SYSCONFDIR` to the final library and configuration
prefixes. For example, a build with `PREFIX=/opt/dev/usr` and
`SYSCONFDIR=/opt/dev/etc` finds its package registry below
`/opt/dev/usr/share/xcselect/toolshim.d`. The default developer root
is the directory above `usr`. Set `DEVELOPER_ROOT` explicitly for other
layouts. Use `DESTDIR` only for staging.

The libraries, shims and prompt receiver accept the caller's compiler
and linker flags. iOS builders that already supply the platform libraries,
deployment target and signatures can pass `PLATFORM_LIBS=`,
`INSTALLONDEMAND_CFLAGS=` and `INSTALLONDEMAND_SIGN=` on the make command line.

## Documentation

- [docs/extensions.md](docs/extensions.md)
  Explains the behavior this project adds beyond Apple's original tools.
- [docs/config.md](docs/config.md)
  Describes the config files, supported keys, rule syntax, and shim registry.
- [xcselect.conf.sample](xcselect.conf.sample)
  Provides a commented starting point for local configuration.
- [docs/libxcselect-mac13-function-map.md](docs/libxcselect-mac13-function-map.md)
  Tracks the macOS 13 `libxcselect` surface used as a reference.

## Configuration

Most non-macOS behavior is controlled through `xcselect.conf` and small
drop-in files. Package managers can also add shim metadata without patching the
main config.

Start with [xcselect.conf.sample](xcselect.conf.sample), then use
[docs/config.md](docs/config.md) when you need the exact key names or merge
rules.

## Install-on-Demand

On iOS, missing developer tools are handled as suggestions first. A prompt may
tell the user which package provides a command and offer to open a package
manager or copy the install command.

Running package installation directly is intentionally separate from the default
flow and must be enabled by configuration.
