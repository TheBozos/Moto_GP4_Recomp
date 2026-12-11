#!/usr/bin/env bash
# The reference set recomp/mgp4_symbols.txt was made from (other ports' discs on this machine, never committed): CoD:WaW's
# stripped SLUS_217.46 named by its port's map (tools/symref.py: the only SDK 3.1 reference), then the SDK 3.0x and 2.x ones.
source "$(dirname "$0")/common.sh"
C=/d/Call_Of_Duty_World_At_War_Recomp
mkdir -p "$ROOT/build/bozo/refs"
"$PYTHON" -I "$ROOT/tools/symref.py" "$C/game/SLUS_217.46" "$ROOT/build/bozo/refs/SLUS_217.46.named.elf" \
    "$C/recomp/cod5_symbols_reviewed.txt" "$C/recomp/cod5_symbols.txt"
exec "$ROOT/scripts/symbols.sh" "$ROOT/build/bozo/refs/SLUS_217.46.named.elf" \
    /d/Shinobido_WOTN_Recomp/game/SCES_539.31 /d/Steambot_Chronicles_Recomp/game/SLUS_213.44 \
    /d/EyeToy_Recomp/game/SCUS_973.19 /d/Breath_Of_Fire_Dragon_Quarter_Recomp/game/SLUS_204.99 \
    /d/YuGiOh_The_Duelists_Of_The_Roses_Recomp/game/SLUS_205.15 /d/DC_Recomp/game/SCUS_971.11 \
    /d/Onimusha_Recomp/game/SLUS_200.18 /d/TMB_Recomp/game_us/SCUS_971.01
