#!/usr/bin/env bash
set -euo pipefail

cache_dir=${1:?Pass the host package archive directory}
cache_hit=${2:-false}
archive="$cache_dir/packages.tar"

upload_packages()
{
    time ssh freebsd 'cat > /tmp/sc-bsd-packages.tar' < "$archive" || return 1
    ssh freebsd sh -s -- "$1" "$2" <<'GUEST'
set -eu
actual=$(cksum < /tmp/sc-bsd-packages.tar)
if [ "$actual" != "$1 $2" ]; then
    printf 'FreeBSD package archive checksum or size did not match: expected %s %s, got %s\n' "$1" "$2" "$actual" >&2
    exit 1
fi
GUEST
}

restore_packages()
{
    (cd "$cache_dir" && sha256sum --check packages.sha256) || return 1
    local checksum size
    read -r checksum size < <(cksum < "$archive") || return 1
    if ! upload_packages "$checksum" "$size"; then
        echo '::warning::Retrying FreeBSD package archive transfer'
        upload_packages "$checksum" "$size" || return 1
    fi
    time ssh freebsd sh -s <<'GUEST'
set -eu
tar -xf /tmp/sc-bsd-packages.tar -C / var/db/pkg/repos var/cache/pkg
rm -f /tmp/sc-bsd-packages.tar
# The cache contains repository metadata acquired through pkg and package files.
# Retain pkg's package integrity checks while reusing the verified catalogue.
PKG_RWHICH_DATABASE=no pkg install -Uy ca_root_nss curl git-lite
GUEST
}

if [ "$cache_hit" = true ]; then
    if restore_packages; then
        exit 0
    fi
    echo '::warning::FreeBSD package archive could not be used; provisioning online'
    # Discard only the disposable guest's repository and download caches.
    ssh freebsd 'rm -rf /var/db/pkg/repos /var/cache/pkg; mkdir -p /var/db/pkg/repos /var/cache/pkg; rm -f /tmp/sc-bsd-packages.tar'
fi

time ssh freebsd 'PKG_RWHICH_DATABASE=no pkg install -y ca_root_nss curl git-lite'

# An existing Actions cache is immutable. A damaged entry will be refreshed
# under the next weekly cache key. The successful online install can be tested now.
if [ "$cache_hit" = true ]; then
    exit 0
fi

mkdir -p "$cache_dir"
if time ssh freebsd 'tar -cf - -C / var/db/pkg/repos var/cache/pkg' > "$archive" &&
    tar -tf "$archive" >/dev/null &&
    (cd "$cache_dir" && sha256sum packages.tar > packages.sha256); then
    du -h "$archive"
    echo 'archive-ready=true' >> "${GITHUB_OUTPUT:?}"
else
    echo '::warning::FreeBSD package archive could not be created'
    rm -f "$archive" "$cache_dir/packages.sha256"
fi
