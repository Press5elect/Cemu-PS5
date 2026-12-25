; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 Press5elect
[Size_and_Patch]
moduleMatches = rpx

.origin = codecave

_packText:
.string "gfx: the pack's patch ran, height %d"

_packEntry:
mflr r0
stwu r1, -0x20(r1)
stw r0, 0x24(r1)
lis r3, _packText@ha
addi r3, r3, _packText@l
li r4, $height
bl import.coreinit.OSReport
lwz r0, 0x24(r1)
addi r1, r1, 0x20
mtlr r0
blr

.callback entry _packEntry
