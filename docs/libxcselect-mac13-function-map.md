# libxcselect macOS 13 Function Map

This maps the local `src/libxcselect` implementation back to the macOS 13
`libxcselect.dylib` symbols recovered in IDA.

## Exported functions

- `src/libxcselect/xcselect_get_developer_dir_path.c`
  - `xcselect_get_developer_dir_path`
  - IDA: `_xcselect_get_developer_dir_path`
- `src/libxcselect/xcselect_developer_dir_matches_path.c`
  - `xcselect_developer_dir_matches_path`
  - IDA: `_xcselect_developer_dir_matches_path`
- `src/libxcselect/xcselect_find_developer_contents_from_path.c`
  - `xcselect_find_developer_contents_from_path`
  - IDA: `_xcselect_find_developer_contents_from_path`
- `src/libxcselect/xcselect_get_version.c`
  - `xcselect_get_version`
  - IDA: `_xcselect_get_version`
- `src/libxcselect/xcselect_host_sdk_path.c`
  - `xcselect_host_sdk_path`
  - IDA: `_xcselect_host_sdk_path`
- `src/libxcselect/xcselect_invoke_xcrun.c`
  - `xcselect_invoke_xcrun`
  - IDA: `_xcselect_invoke_xcrun`
- `src/libxcselect/xcselect_manpaths_get_num_paths.c`
  - `xcselect_manpaths_get_num_paths`
  - IDA: `_xcselect_manpaths_get_num_paths`
- `src/libxcselect/xcselect_manpaths_get_path.c`
  - `xcselect_manpaths_get_path`
  - IDA: `_xcselect_manpaths_get_path`
- `src/libxcselect/xcselect_manpaths_free.c`
  - `xcselect_manpaths_free`
  - IDA: `_xcselect_manpaths_free`
- `src/libxcselect/xcselect_get_manpaths.c`
  - `xcselect_get_manpaths`
  - IDA: `_xcselect_get_manpaths`
- `src/libxcselect/xcselect_bundle_is_developer_tool.c`
  - `xcselect_bundle_is_developer_tool`
  - IDA: `_xcselect_bundle_is_developer_tool`
- `src/libxcselect/xcselect_trigger_install_request.c`
  - `xcselect_trigger_install_request`
  - IDA: `_xcselect_trigger_install_request`

## Internal helper mapping

- `src/libxcselect/xcselect_common.c:path_append`
  - IDA: `sub_190FFB82C`
- `src/libxcselect/xcselect_common.c:path_join`
  - IDA: `sub_190FFB8A4`
- `src/libxcselect/xcselect_common.c:path_exists`
  - IDA: `sub_190FFB7E8`
- `src/libxcselect/xcselect_common.c:path_contains_xcrun`
  - IDA: `sub_190FFBB04`
- `src/libxcselect/xcselect_common.c:path_is_dir`
  - IDA: `sub_190FFB304`
- `src/libxcselect/xcselect_common.c:str_endswith`
  - IDA: `sub_190FFB490`
- `src/libxcselect/xcselect_common.c:get_developer_dir_from_symlink`
  - IDA: `sub_190FFB228`
- `src/libxcselect/xcselect_common.c:osversion_major`
  - IDA: `sub_190FFC7DC`
- `src/libxcselect/xcselect_common.c:sdks_at_path`
  - IDA: `sub_190FFBEC4`
- `src/libxcselect/xcselect_common.c:xcselect_invoke_xcrun_via_library`
  - IDA: `sub_190FFC250`
- `src/libxcselect/xcselect_common.c:xcselect_invoke_xcrun_via_binary`
  - IDA: `sub_190FFC360`
- `src/libxcselect/xcselect_common.c:xcselect_manpaths_append`
  - IDA: `sub_190FFC6E8`
- `src/libxcselect/xcselect_get_manpaths.c:block thunk passed to xcrun_iter_manpaths`
  - IDA: `sub_190FFC6E0`
- `src/libxcselect/xcselect_common.c:lazyCFSymbol`
  - IDA: `sub_190FFCBFC`
- `src/libxcselect/xcselect_common.c:dispatch_once CF dlopen init inside lazyCFSymbol`
  - IDA: `sub_190FFCC70`
- `src/libxcselect/xcselect_common.c:errno -> _os_assumes_log wrapper used by osversion_major`
  - IDA: `sub_190FFCC9C`
- `src/misc/is_path_xcrun_shim.c:is_path_xcrun_shim`
  - IDA: `sub_190FFB4F8`
- `src/libxcselect/xcselect_common.c:unknown utility install-request block body`
  - IDA: `sub_190FFC884`

## Notes

- The local code is not laid out one file per IDA function, but the mapping
  above is the effective function-by-function correspondence used in the
  original rewrite.
- `sub_190FFC884` is not a standalone local function right now. Its logic is
  implemented inline in the block passed to `xcrun_set_unknown_utility_handler`.
