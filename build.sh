#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
OUT="$ROOT/build"
VERSION="${VERSION:-1.1.0}"
MODULE_CACHE="${MODULE_CACHE:-/tmp/swift-module-cache}"

# Pick SDK: explicit $SDK -> MacOSX15.4.sdk if present -> active xcrun SDK
if [ -n "${SDK:-}" ]; then
    USE_SDK="$SDK"
elif [ -d "/Library/Developer/CommandLineTools/SDKs/MacOSX15.4.sdk" ]; then
    USE_SDK="/Library/Developer/CommandLineTools/SDKs/MacOSX15.4.sdk"
else
    USE_SDK="$(xcrun --sdk macosx --show-sdk-path)"
fi

echo "==> Using SDK: $USE_SDK"
echo "==> Building version: $VERSION"
mkdir -p "$OUT" "$MODULE_CACHE"

echo "==> Building HuaweiWMI.kext (x86_64)..."
KEXT="$OUT/HuaweiWMI.kext"
rm -rf "$KEXT"
mkdir -p "$KEXT/Contents/MacOS"
cp "$ROOT/kext/Info.plist" "$KEXT/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$KEXT/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleVersion $VERSION" "$KEXT/Contents/Info.plist"

/usr/bin/clang++ -arch x86_64 \
    -isysroot "$USE_SDK" \
    -I"$USE_SDK/System/Library/Frameworks/Kernel.framework/Headers" \
    -mkernel -fno-exceptions -fno-rtti -fno-common -fno-builtin \
    -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -D__KERNEL__ \
    -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unnecessary-virtual-specifier -mmacosx-version-min=12.0 \
    -c "$ROOT/kext/HuaweiWMI.cpp" -o "$OUT/HuaweiWMI.o"

/usr/bin/clang++ -arch x86_64 \
    -isysroot "$USE_SDK" \
    -mkernel -Xlinker -kext -nostdlib \
    -mmacosx-version-min=12.0 \
    "$OUT/HuaweiWMI.o" -o "$KEXT/Contents/MacOS/HuaweiWMI"

echo "==> Building huawei-ctl CLI..."
/usr/bin/clang -arch x86_64 -O2 -Wall -Wextra \
    -mmacosx-version-min=12.0 \
    -framework IOKit -framework CoreFoundation \
    "$ROOT/cli/huawei-ctl.c" -o "$OUT/huawei-ctl"

echo "==> Generating AppIcon.icns..."
APP="$OUT/HuaweiControl.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$OUT/huawei-ctl" "$APP/Contents/MacOS/huawei-ctl"

/usr/bin/swiftc -O -target x86_64-apple-macos12.0 \
    -module-cache-path "$MODULE_CACHE" \
    "$ROOT/app/gen_icon.swift" -o "$OUT/gen_icon"
"$OUT/gen_icon" "$APP/Contents/Resources/AppIcon.icns"
rm -f "$OUT/gen_icon"

echo "==> Building HuaweiControl.app..."
cat > "$APP/Contents/Info.plist" << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleExecutable</key>
	<string>HuaweiControl</string>
	<key>CFBundleIconFile</key>
	<string>AppIcon</string>
	<key>CFBundleIdentifier</key>
	<string>com.miendert.HuaweiControl</string>
	<key>CFBundleName</key>
	<string>HuaweiControl</string>
	<key>CFBundlePackageType</key>
	<string>APPL</string>
	<key>CFBundleShortVersionString</key>
	<string>${VERSION}</string>
	<key>LSUIElement</key>
	<true/>
	<key>NSHighResolutionCapable</key>
	<true/>
</dict>
</plist>
EOF

/usr/bin/swiftc -O -target x86_64-apple-macos12.0 \
    -module-cache-path "$MODULE_CACHE" \
    "$ROOT/app/HuaweiControl.swift" -o "$APP/Contents/MacOS/HuaweiControl"

rm -rf "$OUT/HuaweiWMI.o"
echo "==> Build complete:"
ls -la "$OUT"
