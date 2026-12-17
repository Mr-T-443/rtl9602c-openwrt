#!/usr/bin/env bash
# Exercise the release gate without downloading firmware or touching a device.
set -euo pipefail
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
printf 'synthetic image\n' > "$work/test.tar"
(cd "$work" && sha256sum test.tar > expected)
verify() {
    make -s verify IMAGE_DIR="$work" CHECK="$work/expected"
}
expect_failure() {
    if verify > /dev/null 2>&1; then
        echo "unexpected verification success for $1" >&2
        exit 1
    fi
}
verify
touch "$work/root-password-test.txt"
expect_failure 'credential file'
rm "$work/root-password-test.txt"
printf 'modified\n' >> "$work/test.tar"
expect_failure 'modified archive'
rm "$work/test.tar"
expect_failure 'missing archive'
echo 'All verification checks passed.'
