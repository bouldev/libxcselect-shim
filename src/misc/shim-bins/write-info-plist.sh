#!/bin/sh

set -eu

if [ "$#" -ne 3 ]; then
	echo "usage: $0 output executable identifier" >&2
	exit 64
fi

output=$1
executable=$2
identifier=$3
version=${SHIM_BUNDLE_VERSION:-1}

cat > "$output" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleExecutable</key>
	<string>${executable}</string>
	<key>CFBundleIdentifier</key>
	<string>${identifier}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>${executable}</string>
	<key>CFBundleVersion</key>
	<string>${version}</string>
</dict>
</plist>
EOF
