#!/bin/sh
# One-time setup of the voice prompts and a silent set (speaker-volume-works uses it at volume 0), on the camera, as root.
# Run it from a folder that holds on/*.wav and off/silent.wav (this folder of the repo, copied over).
#   /app/res/voice_on/   the stock folder, renamed, with the files from on/ written over the stock ones
#   /app/res/voice_off/  silent.wav, and every sound linked to it (prompts, siren, doorbell)
#   /app/res/wav         link to voice_on or voice_off; speaker-volume-works switches it (volume 0 = voice_off)
# /app/res is small (512 KB, JFFS2): beep.wav is written first, as it shrinks the most, and each old file is
# deleted before its new one is written. Run again to rewrite the files from on/; the link is kept.
set -e
R=/app/res
S=$(pwd)
if [ ! -L $R/wav ]; then
    [ -d $R/wav ] || { echo "no $R/wav folder"; exit 1; }
    mv $R/wav $R/voice_on && ln -s voice_on $R/wav    # the folder is never missing for more than a moment
fi
for f in beep $(cd $S/on && ls *.wav | sed 's/\.wav$//' | grep -v '^beep$'); do
    rm -f $R/voice_on/$f.wav && sync
    cp $S/on/$f.wav $R/voice_on/$f.wav && sync
done
mkdir -p $R/voice_off
cp $S/off/silent.wav $R/voice_off/silent.wav
for n in welcome wifi_on op0 prompt reset upgrade wifi_unknown beep doorbell; do ln -sf silent.wav $R/voice_off/$n.wav; done
sync
ls -l $R $R/voice_on $R/voice_off
df -k $R | tail -1
