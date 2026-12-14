#!/bin/sh
# Install the Debian 12 packages every Debian-based CI job uses (same set as
# a Debian 12 dev host, see README "Build"), then print the versions of the
# ones that end up in the release binaries.
set -eu
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q --no-install-recommends \
	build-essential ca-certificates git curl wget file patch perl \
	bc bison flex libssl-dev zlib1g-dev libelf-dev kmod cpio rsync zip unzip \
	xz-utils bzip2 gzip ccache device-tree-compiler e2fsprogs \
	gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi \
	gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi \
	python3 python3-venv python3-pip python3-pil \
	qemu-system-arm mtools fdisk
rm -rf /var/lib/apt/lists/*
dpkg-query -W -f '${Package} ${Version}\n' gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi \
	gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi gcc \
	device-tree-compiler python3 qemu-system-arm ccache zip
