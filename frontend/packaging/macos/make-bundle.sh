#!/bin/bash
# Builds Echo.app from an already built Echo, next to it in the build folder.
# Run from anywhere: frontend/packaging/macos/make-bundle.sh [build folder, default: <repo>/build]
set -euo pipefail

# A reverse-domain name that identifies the app to macOS (permissions are remembered by it), so choose it once
bundleIdentifier="com.kylejussab.echo"

repositoryRoot="$(cd "$(dirname "$0")/../../.." && pwd)"
frontendFolder="$repositoryRoot/frontend"
buildFolder="${1:-$repositoryRoot/build}"
executable="$buildFolder/frontend/Echo"

if [ ! -f "$executable" ]; then
	echo "Build Echo first: $executable does not exist"
	exit 1
fi

# The version comes from Release.h, so the bundle can't disagree with the user agent RetroAchievements sees
releaseHeader="$frontendFolder/src/app/Release.h"
versionPart() { sed -n "s/.*int $1 = \([0-9]*\);.*/\1/p" "$releaseHeader"; }
version="$(versionPart major).$(versionPart minor).$(versionPart patch)"
if ! [[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
	echo "Could not read the version from $releaseHeader (got '$version')"
	exit 1
fi

# The name macOS shows comes from Release.h: in Finder, the Dock and the menu bar. The executable inside stays "Echo".
bundleName="$(sed -n 's/.*displayName = "\(.*\)";.*/\1/p' "$releaseHeader")"
if [ -z "$bundleName" ]; then
	echo "Could not read displayName from $releaseHeader"
	exit 1
fi
bundle="$buildFolder/frontend/$bundleName.app"

# The oldest macOS the binary was built for
minimumMacos="$(otool -l "$executable" | awk '/minos/ {print $2; exit}')"

echo "Making $bundleName.app $version (macOS $minimumMacos or later)"
rm -rf "$bundle"
mkdir -p "$bundle/Contents/MacOS" "$bundle/Contents/Frameworks" "$bundle/Contents/Resources"

sed -e "s/@IDENTIFIER@/$bundleIdentifier/g" -e "s/@DISPLAY_NAME@/$bundleName/g" -e "s/@VERSION@/$version/g" -e "s/@MINIMUM_MACOS@/$minimumMacos/g" \
	"$frontendFolder/packaging/macos/Info.plist.in" > "$bundle/Contents/Info.plist"

cp "$executable" "$bundle/Contents/MacOS/Echo"

# Resources: the same folders the build copies next to the executable, plus the BIOS (for private test builds only)
for resource in data fonts icons shaders web; do
	cp -R "$frontendFolder/$resource" "$bundle/Contents/Resources/"
done

cp "$frontendFolder/packaging/macos/Credits.html" "$bundle/Contents/Resources/"

# The app icon, made from the logo with macOS's own tools. The logo has to be a 1024x1024 PNG.
iconSource="$frontendFolder/packaging/macos/icon.png"
if [ ! -f "$iconSource" ]; then
	echo "Put the logo at $iconSource (1024x1024 PNG)"
	exit 1
fi
iconWidth="$(sips -g pixelWidth "$iconSource" | awk '/pixelWidth/ {print $2}')"
iconHeight="$(sips -g pixelHeight "$iconSource" | awk '/pixelHeight/ {print $2}')"
if [ "$iconWidth" != "1024" ] || [ "$iconHeight" != "1024" ]; then
	echo "The logo is ${iconWidth}x${iconHeight}, it has to be 1024x1024"
	exit 1
fi

iconset="$buildFolder/frontend/Echo.iconset"
rm -rf "$iconset"
mkdir -p "$iconset"
for size in 16 32 128 256 512; do
	sips -z $size $size "$iconSource" --out "$iconset/icon_${size}x${size}.png" > /dev/null
	sips -z $((size * 2)) $((size * 2)) "$iconSource" --out "$iconset/icon_${size}x${size}@2x.png" > /dev/null
done
iconutil -c icns "$iconset" -o "$bundle/Contents/Resources/Echo.icns"
rm -rf "$iconset"

# SDL3 goes inside the app, and the executable is pointed at that copy instead of /opt/homebrew
sdlOriginal="$(otool -L "$executable" | awk '/libSDL3/ {print $1; exit}')"
sdlName="$(basename "$sdlOriginal")"
cp -L "$sdlOriginal" "$bundle/Contents/Frameworks/$sdlName"
chmod u+w "$bundle/Contents/Frameworks/$sdlName"
install_name_tool -id "@rpath/$sdlName" "$bundle/Contents/Frameworks/$sdlName"
install_name_tool -change "$sdlOriginal" "@rpath/$sdlName" "$bundle/Contents/MacOS/Echo"
install_name_tool -add_rpath "@executable_path/../Frameworks" "$bundle/Contents/MacOS/Echo"

# Nothing in the bundle may still depend on a library that only exists on this Mac
if otool -L "$bundle/Contents/MacOS/Echo" "$bundle/Contents/Frameworks/$sdlName" | grep -E "/opt/homebrew|/usr/local"; then
	echo "The lines above still point at Homebrew libraries, which won't exist on other Macs"
	exit 1
fi

# An ad-hoc signature is enough to run on this Mac. Other Macs need a Developer ID and notarization, which comes later.
codesign --force --deep --sign - "$bundle"
codesign --verify --verbose "$bundle"

echo "Done: $bundle ($(du -sh "$bundle" | cut -f1))"