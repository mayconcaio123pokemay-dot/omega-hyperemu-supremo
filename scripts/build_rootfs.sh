#!/usr/bin/env bash
set -euo pipefail

OUT_DIR="${1:-images}"
IMG_NAME="api-rootfs.img"
IMG_SIZE_MB="${IMG_SIZE_MB:-256}"
ALPINE_VERSION="${ALPINE_VERSION:-3.20}"
ARCH="x86_64"

mkdir -p "$OUT_DIR"
WORK="$(mktemp -d)"
trap 'sudo umount "$WORK/mnt" 2>/dev/null || true; rm -rf "$WORK"' EXIT

TARBALL="$WORK/alpine-minirootfs.tar.gz"
ROOTFS_URL="https://dl-cdn.alpinelinux.org/alpine/v${ALPINE_VERSION}/releases/${ARCH}/alpine-minirootfs-${ALPINE_VERSION}.0-${ARCH}.tar.gz"

echo "[1/4] Baixando Alpine minirootfs (${ALPINE_VERSION})..."
curl -fsSL "$ROOTFS_URL" -o "$TARBALL"

echo "[2/4] Criando imagem sparse de ${IMG_SIZE_MB} MiB em ${OUT_DIR}/${IMG_NAME}..."
truncate -s "${IMG_SIZE_MB}M" "${OUT_DIR}/${IMG_NAME}"
mkfs.ext4 -F -L aether-root "${OUT_DIR}/${IMG_NAME}" >/dev/null

echo "[3/4] Extraindo rootfs e configurando init mínimo..."
mkdir -p "$WORK/mnt"
sudo mount -o loop "${OUT_DIR}/${IMG_NAME}" "$WORK/mnt"
sudo tar -xzf "$TARBALL" -C "$WORK/mnt"

sudo tee "$WORK/mnt/sbin/aether-init" >/dev/null << 'INIT_EOF'
#!/bin/sh
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
ip link set lo up
echo "[aether-guest] rootfs mínimo pronto"
exec /bin/sh
INIT_EOF
sudo chmod +x "$WORK/mnt/sbin/aether-init"

echo "[4/4] Finalizando..."
sudo sync
sudo umount "$WORK/mnt"
echo "OK: ${OUT_DIR}/${IMG_NAME} criado. Passe init=/sbin/aether-init na cmdline do kernel."
