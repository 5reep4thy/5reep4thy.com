#!/bin/bash
# One-time catch-up update for the Arch MacBook Air (last updated April 2025).
# Its only network is Broadcom Wi-Fi, whose driver must match the kernel, so this:
#   1. saves the current system, with a boot menu entry that starts it
#   2. updates everything, switching to the Wi-Fi driver that is compiled on the machine
#   3. installs the long-term kernel as well, and boots a kernel that has the driver
# It never reboots by itself. If it stops early, fix the cause and run it again.
set -euo pipefail

SNAPSHOT=/.snapshots/before-update
SAVED=/boot/before-update
step() { printf '\n== %s\n' "$*"; }
die() { printf '\nSTOPPED: %s\n' "$*" >&2; exit 1; }

[ "$(id -u)" = 0 ] || die "run this with sudo."
[ "$(cat /sys/class/dmi/id/product_name)" = MacBookAir7,2 ] || die "this script is only for the MacBook Air it was written for."
[ "$(cat /sys/class/power_supply/ADP1/online)" = 1 ] || die "plug in the charger first."
# Losing power halfway through could leave it unable to start.
charge=$(cat /sys/class/power_supply/BAT0/capacity)
[ "$charge" -ge 40 ] || die "the battery is at $charge%. Let it charge to 40% first."
trap 'printf "\nDid not finish. Do NOT reboot yet: run this again, or ask for help with the message above.\n" >&2' ERR

step "Saving the current system"
if [ -e "$SAVED/complete" ]; then
  echo "Already saved."
else
  rm -rf "$SAVED"
  [ -e "$SNAPSHOT" ] && btrfs subvolume delete "$SNAPSHOT"
  btrfs subvolume snapshot / "$SNAPSHOT"
  sed -i 's|subvol=/@\([[:space:],]\)|subvol=/@.snapshots/before-update\1|' "$SNAPSHOT/etc/fstab"
  mkdir "$SAVED"
  cp /boot/vmlinuz-linux /boot/initramfs-linux.img /boot/intel-ucode.img /boot/EFI/BOOT/BOOTX64.EFI /boot/grub/grub.cfg "$SAVED/"
  cp /etc/default/grub "$SAVED/default-grub"
  cat > /boot/grub/custom.cfg <<EOF
menuentry 'Arch Linux before the update' {
  insmod part_gpt
  insmod fat
  search --no-floppy --fs-uuid --set=root $(findmnt -no UUID /boot)
  linux /before-update/vmlinuz-linux root=UUID=$(findmnt -no UUID /) rw rootflags=subvol=@.snapshots/before-update zswap.enabled=0 rootfstype=btrfs
  initrd /before-update/intel-ucode.img /before-update/initramfs-linux.img
}
EOF
  sync
  touch "$SAVED/complete"
fi

step "Making sure SSH starts after a reboot"
systemctl enable sshd

step "Updating. Press Enter to accept pacman's suggested answers"
pacman -Sy --needed --noconfirm archlinux-keyring
# https://archlinux.org/news/linux-firmware-2025061312fe085f-5-upgrade-requires-manual-intervention/
if firmware=$(pacman -Q linux-firmware 2>/dev/null) && [ "$(vercmp "${firmware#* }" 20250613.12fe085f-5)" -lt 0 ]; then
  pacman -Rdd --noconfirm linux-firmware
fi
# The old prebuilt driver no longer exists in Arch and conflicts with its replacement.
# It stays loaded in memory, so the connection survives.
if pacman -Qq broadcom-wl >/dev/null 2>&1; then
  pacman -Rdd --noconfirm broadcom-wl
fi
# Arch has dropped these too, and they block the new libxml2. Only VS Code used them,
# and its update brings the version it needs.
for old in electron32 electron34; do
  if pacman -Qq "$old" >/dev/null 2>&1; then
    pacman -Rdd --noconfirm "$old"
  fi
done
pacman -Syu --needed linux-firmware linux linux-headers linux-lts linux-lts-headers \
  dkms broadcom-wl-dkms base-devel cmake boost openssl sqlite

step "Checking the Wi-Fi driver"
boot=
for kernel in linux-lts linux; do
  for dir in /usr/lib/modules/*; do
    [ "$(cat "$dir/pkgbase" 2>/dev/null)" = "$kernel" ] || continue
    if [ -n "$(find "$dir" -name 'wl.ko*' -print -quit)" ]; then
      echo "$kernel (${dir##*/}): driver ready"
      [ -n "$boot" ] || boot=$kernel
    else
      echo "$kernel (${dir##*/}): NO driver"
    fi
  done
done
[ -n "$boot" ] || die "the Wi-Fi driver was not built for any kernel. Do NOT reboot: it would come back without a network."
[ -s "/boot/vmlinuz-$boot" ] && [ -s "/boot/initramfs-$boot.img" ] || die "kernel files for $boot are missing from /boot. Do NOT reboot."

step "Updating the boot menu to start $boot"
sed -i '/^GRUB_TOP_LEVEL=/d' /etc/default/grub
echo "GRUB_TOP_LEVEL=\"/boot/vmlinuz-$boot\"" >> /etc/default/grub
grub-install --target=x86_64-efi --efi-directory=/boot --removable
grub-mkconfig -o /boot/grub/grub.cfg
first=$(grep -m1 -oE '/vmlinuz-[^ ]+' /boot/grub/grub.cfg)
[ "$first" = "/vmlinuz-$boot" ] || die "the boot menu would start $first instead of $boot. Do NOT reboot."

step "Finished. Safe to reboot: sudo reboot"
echo "If it does not come back, open the MacBook and pick 'Arch Linux before the update' in the boot menu."
