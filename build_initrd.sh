#!/usr/bin/env bash
mkdir -p initrd_root
echo "Hello from mini-os initrd!" > initrd_root/readme.txt
echo "timezone -4" > initrd_root/system.cfg
echo "alias copy=cp" >> initrd_root/system.cfg
echo "alias move=mv" >> initrd_root/system.cfg
echo "alias del=rm" >> initrd_root/system.cfg
echo "sound on" >> initrd_root/system.cfg
echo "set os=mini-os 1.0" >> initrd_root/system.cfg
cp build/demo initrd_root/demo
cp music.cfg initrd_root/ringtone
cp build/edit initrd_root/edit
cp build/ring3-smoke initrd_root/ring3-smoke
if [[ -f build/newlib-smoke ]]; then
    cp build/newlib-smoke initrd_root/newlib-smoke
fi
cp LICENSE initrd_root

# Create uncompressed tar archive
tar -cvf initrd.tar -C initrd_root .
rm -rf initrd_root