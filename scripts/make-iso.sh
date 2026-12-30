#!/usr/bin/env bash
# Packs $ROOT into a hybrid ISO that starts on BIOS, UEFI and Secure Boot PCs,
# from a USB stick or a DVD. Called by build.sh.
set -euo pipefail
: "${HERE:?run this through build.sh}" "${ROOT:?}" "${WORK:?}" "${ISO:?}"
[ -e "${ROOT:?}/.windi-build-root" ] || { echo "error: $ROOT is not a Windi build folder" >&2; exit 1; }
source "$HERE/config/windi.conf"

I="${WORK:?}/iso"; rm -rf "${I:?}"
mkdir -p "$I"/{casper,.disk,boot/grub/{fonts,i386-pc,x86_64-efi},EFI/BOOT} "$(dirname "$ISO")"
c() { chroot "${ROOT:?}" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LANG=C.UTF-8 "$@"; }

kernel="$(ls "$ROOT"/boot/vmlinuz-* | sort -V | tail -1)"; ver="${kernel##*/vmlinuz-}"
cp "$kernel" "$I/casper/vmlinuz"
cp "$ROOT/boot/initrd.img-$ver" "$I/casper/initrd"
c dpkg-query -W -f '${Package} ${Version}\n' > "$I/casper/filesystem.manifest"
du -sx --block-size=1 "$ROOT" | cut -f1 > "$I/casper/filesystem.size"
echo "$OS_PRETTY $OS_BUILD - amd64 ($(date -u +%Y%m%d))" > "$I/.disk/info"

echo "  - compressing the system (kernel $ver)"
mksquashfs "$ROOT" "$I/casper/filesystem.squashfs" -comp zstd -Xcompression-level "${SQUASH_LEVEL:-17}" -b 1M -noappend -no-progress -quiet \
  -wildcards -e '.windi-build-root' 'boot/initrd.img*' 'proc/*' 'sys/*' 'dev/*' 'run/*' 'tmp/*' 'var/cache/apt/archives/*.deb'

echo "  - boot loaders"
sed "s/@NAME@/$OS_PRETTY/g" "$HERE/assets/grub.cfg" > "$I/boot/grub/grub.cfg"
cp "$ROOT/usr/share/grub/unicode.pf2" "$I/boot/grub/fonts/"
mkdir -p "$I/boot/grub/themes"; cp -r "$ROOT/boot/grub/themes/windi" "$I/boot/grub/themes/windi"
cp "$ROOT"/usr/lib/grub/i386-pc/*.{mod,lst} "$I/boot/grub/i386-pc/"
cp "$ROOT"/usr/lib/grub/x86_64-efi/*.{mod,lst} "$I/boot/grub/x86_64-efi/"
c grub-mkimage -O i386-pc-eltorito -p /boot/grub -o /boot/eltorito.img biosdisk iso9660 part_msdos part_gpt normal linux search configfile
mv "$ROOT/boot/eltorito.img" "$I/boot/grub/i386-pc/eltorito.img"
shim="$ROOT/usr/lib/shim/shimx64.efi.signed.latest"; [ -e "$shim" ] || shim="$ROOT/usr/lib/shim/shimx64.efi.signed"
cp -L "$shim" "$I/EFI/BOOT/BOOTX64.EFI"
cp "$ROOT/usr/lib/grub/x86_64-efi-signed/gcdx64.efi.signed" "$I/EFI/BOOT/grubx64.efi"
cp -L "$ROOT/usr/lib/shim/mmx64.efi" "$I/EFI/BOOT/mmx64.efi"
rm -f "${WORK:?}/efi.img"; truncate -s 8M "$WORK/efi.img"; mformat -i "$WORK/efi.img" -v WINDI_EFI ::
mcopy -s -i "$WORK/efi.img" "$I/EFI" ::

( cd "$I" && find . -type f ! -name md5sum.txt ! -path './boot/grub/i386-pc/eltorito.img' -print0 | xargs -0 -P4 -n50 md5sum > md5sum.txt )

echo "  - writing the ISO"
xorriso -as mkisofs -quiet -r -V "WINDI_${OS_VERSION}" -J -joliet-long -l -iso-level 3 \
  --grub2-mbr "$ROOT/usr/lib/grub/i386-pc/boot_hybrid.img" -partition_offset 16 --mbr-force-bootable \
  -append_partition 2 28732ac11ff8d211ba4b00a0c93ec93b "$WORK/efi.img" -appended_part_as_gpt \
  -iso_mbr_part_type a2a0d0ebe5b9334487c068b6b72699c7 \
  -c boot.catalog -b boot/grub/i386-pc/eltorito.img -no-emul-boot -boot-load-size 4 -boot-info-table --grub2-boot-info \
  -eltorito-alt-boot -e '--interval:appended_partition_2:::' -no-emul-boot \
  -o "$ISO" "$I"
( cd "$(dirname "$ISO")" && sha256sum "$(basename "$ISO")" > "$(basename "$ISO").sha256" )
ls -lh "$ISO"
