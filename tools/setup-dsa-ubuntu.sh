#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: tools/setup-dsa-ubuntu.sh [--configure-dsa dsaN]

Install benchmark prerequisites on Ubuntu 24.04 x86-64 using sudo. Optionally
configure a currently disabled DSA device with one shared userspace queue.
The optional step loads idxd, changes device configuration, and grants the
invoking user access to the created queue until the device node is recreated.
EOF
}

device=""
case $# in
  0) ;;
  1) [[ $1 == --help ]] && { usage; exit 0; }; usage >&2; exit 2 ;;
  2) [[ $1 == --configure-dsa && $2 =~ ^dsa[0-9]+$ ]] || { usage >&2; exit 2; }; device=$2 ;;
  *) usage >&2; exit 2 ;;
esac

. /etc/os-release
[[ ${ID:-} == ubuntu && ${VERSION_ID:-} == 24.04 && $(uname -m) == x86_64 ]] || {
  echo 'This setup script requires Ubuntu 24.04 on x86-64.' >&2; exit 1;
}
[[ ${EUID} != 0 ]] || { echo 'Run as the benchmark user, not root; sudo is used when needed.' >&2; exit 1; }
command -v sudo >/dev/null || { echo 'sudo is required.' >&2; exit 1; }

sudo apt-get update
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y \
  build-essential clang cmake m4 ninja-build pkg-config git curl ca-certificates python3 pciutils linux-libc-dev \
  accel-config acl

# Bazelisk selects the Bazel version from the repository's .bazelversion.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -fL --retry 3 -o "$tmp/bazelisk" \
  https://github.com/bazelbuild/bazelisk/releases/download/v1.31.0/bazelisk-linux-amd64
printf '%s  %s\n' '37c6c243a5a0d2cb6a16a74012c108c47ae9eb5c0455251881e66e7f393a4ce1' "$tmp/bazelisk" | sha256sum -c -
sudo install -m 0755 "$tmp/bazelisk" /usr/local/bin/bazel

if [[ -z $device ]]; then
  echo 'Installed prerequisites. To configure a fresh DSA device, rerun with --configure-dsa dsaN.'
  exit 0
fi

sudo modprobe idxd
sys=/sys/bus/dsa/devices
id=${device#dsa}
queue=wq${id}.0
engine=engine${id}.0
[[ -d $sys/$device && -d $sys/$queue && -d $sys/$engine ]] || {
  echo "Missing $device, $queue, or $engine; check DSA exposure and idxd support." >&2; exit 1;
}
[[ $(cat "$sys/$device/state") == disabled ]] || {
  echo "$device is already enabled; refusing to change existing device configuration." >&2; exit 1;
}
for existing_queue in "$sys"/wq"$id".*; do
  [[ -e $existing_queue ]] || continue
  [[ $(cat "$existing_queue/state") == disabled ]] || {
    echo "An existing work queue is enabled: $existing_queue" >&2; exit 1;
  }
done
queue_size=$(cat "$sys/$device/max_work_queues_size")
[[ $queue_size =~ ^[0-9]+$ && $queue_size -ge 2 ]] || {
  echo 'Cannot determine a usable DSA work queue size.' >&2; exit 1;
}
(( queue_size > 32 )) && queue_size=32
max_transfer=$(cat "$sys/$device/max_transfer_size")
[[ $max_transfer =~ ^[0-9]+$ && $max_transfer -ge 67108864 ]] || {
  echo 'This DSA device cannot transfer the benchmark maximum of 64 MiB in one operation.' >&2; exit 1;
}
sudo accel-config config-engine "$device/$engine" --group-id=0
sudo accel-config config-wq "$device/$queue" --group-id=0 --priority=1 \
  --wq-size="$queue_size" --threshold="$((queue_size - 1))" --type=user \
  --name=memcopy-bench --mode=shared --driver-name=user --block-on-fault=1 \
  --max-transfer-size=67108864
sudo accel-config enable-device "$device"
sudo accel-config enable-wq "$device/$queue"
[[ -c /dev/dsa/$queue ]] || { echo "Missing /dev/dsa/$queue after enabling the queue." >&2; exit 1; }
sudo setfacl -m "u:$(id -u):rw" "/dev/dsa/$queue"
echo "Configured /dev/dsa/$queue for user $(id -un). Access and configuration may need restoring after reboot."
