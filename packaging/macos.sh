#!/bin/bash
set -euo pipefail
version=$1
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
ditto dist/plate.plugin "$stage/root/plate.plugin"
# Replace an earlier manual copy in place. Never relocate to another bundle
# with the same identifier (for example, an unpacked ZIP in Downloads).
pkgbuild --analyze --root "$stage/root" "$stage/components.plist"
plutil -replace 0.BundleIsRelocatable -bool NO "$stage/components.plist"
plutil -replace 0.BundleIsVersionChecked -bool NO "$stage/components.plist"
plutil -replace 0.BundleOverwriteAction -string upgrade "$stage/components.plist"
pkgbuild --root "$stage/root" --component-plist "$stage/components.plist" \
  --install-location "/Library/Application Support/obs-studio/plugins" \
  --identifier com.github.mixxorz.plate.pkg --version "$version" "$stage/plate.pkg"
productbuild --distribution packaging/distribution.xml --package-path "$stage" plate-macos.pkg
