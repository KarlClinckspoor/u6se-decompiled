# What the sessions reach

Written by `python3 tools/se/coverage.py`: the port replaying every session of
`tests/replay/sessions.toml`, with the fixes off, with its own and with all. The sessions prove
the port equal to DOS only in the code they run. A function listed under "Never run" is unproved.

| Part | Functions run | Lines run |
|---|---|---|
| GAME.EXE's sources (`SRC/`) | 311 of 479 (64%) | 5882 of 12016 (48%) |
| SAVAGE.EXE's sources (`SRC_S/`) | 105 of 143 (73%) | 1591 of 2674 (59%) |
| the port's own C (`port/`) | 215 of 504 (42%) | 1909 of 10085 (18%) |
| the shared runtime (`runtime/`) | 240 of 376 (63%) | 1816 of 3430 (52%) |

## GAME.EXE's sources

| File | Functions run | Lines run |
|---|---|---|
| `SRC/combat.c` | 47 of 65 (72%) | 706 of 1501 (47%) |
| `SRC/console.c` | 33 of 38 (86%) | 765 of 1053 (72%) |
| `SRC/disk.c` | 4 of 7 (57%) | 52 of 123 (42%) |
| `SRC/egg.c` | 6 of 7 (85%) | 101 of 150 (67%) |
| `SRC/gameloop.c` | 12 of 16 (75%) | 453 of 809 (55%) |
| `SRC/gfx.c` | 20 of 24 (83%) | 439 of 603 (72%) |
| `SRC/main.c` | 10 of 11 (90%) | 220 of 309 (71%) |
| `SRC/map.c` | 11 of 13 (84%) | 226 of 361 (62%) |
| `SRC/music.c` | 11 of 13 (84%) | 108 of 149 (72%) |
| `SRC/npctrack.c` | 33 of 50 (66%) | 604 of 1321 (45%) |
| `SRC/objcmd.c` | 21 of 101 (20%) | 302 of 2515 (12%) |
| `SRC/object.c` | 56 of 68 (82%) | 883 of 1180 (74%) |
| `SRC/rest.c` | 0 of 7 (0%) | 0 of 201 (0%) |
| `SRC/spell.c` | 9 of 12 (75%) | 238 of 333 (71%) |
| `SRC/status.c` | 20 of 25 (80%) | 280 of 374 (74%) |
| `SRC/talk.c` | 2 of 2 (100%) | 30 of 33 (90%) |
| `SRC/talkdr.c` | 12 of 15 (80%) | 319 of 838 (38%) |
| `SRC/visible.c` | 4 of 5 (80%) | 156 of 163 (95%) |

### Never run

- `SRC/combat.c`: `ComputeLevel`, `GetArmorPoints`, `IsCliffEdgeS`, `IsCliffEdgeE`, `IsBoulderStopTile`, `BoulderBlockedAt`, `BoulderLandsAt`, `BoulderInWater`, `BoulderMoveTo`, `PushBoulder`, `DeviceBlast`, `CloneObject`, `TreeFallCrush`, `COMBAT_PickBlastTarget`, `COMBAT_AI_Retreat`, `COMBAT_AI_Like`, `COMBAT_AI_Unfriendly`, `COMBAT_AI_Immobile`
- `SRC/console.c`: `CON_PutStrAt`, `mkMouseDir`, `MouseInPartyView`, `MouseInPortraitView`, `mkMouseCommand`
- `SRC/disk.c`: `DISK_NullCallback`, `DISK_Reconfirm`, `DISK_full`
- `SRC/egg.c`: `EGG_CombatRange`
- `SRC/gameloop.c`: `SetTileAnimation`, `DrawClockHands`, `RedrawMapWithObjects`, `ReadDecNumber`
- `SRC/gfx.c`: `MagicWind`, `AnimWebs`, `AnimHailStorm`, `ShakeScreen`
- `SRC/main.c`: `FileErrorHandler`
- `SRC/map.c`: `GoThroughEntrance`, `GoThroughTeleporter`
- `SRC/music.c`: `MUS_MorningSong`, `MUS_StopSfx`
- `SRC/npctrack.c`: `IsRaftAtShore`, `RaftCanMove`, `HasThreeStepFrames`, `IsHumanoid`, `Board`, `Unboard`, `FindAdjacentPlate`, `FindFurnitureHere`, `PTH_BuildPath`, `PTH_Visit`, `PTH_ReversePath`, `__DoOnPath`, `ApproachNearestMember`, `TalkToParty`, `IsHumanType`, `PTH_AddObjResist`, `__ComputeResistance`
- `SRC/objcmd.c`: `GetObjUser`, `Cutscene1`, `Cutscene2`, `Cutscene3`, `Cutscene4`, `GetObjXOrVehicle`, `GetObjYOrVehicle`, `GetOuterHolder`, `ResistStrVsStr`, `IsShoreTile`, `IsTreeTile`, `IsIngredientType`, `CanPutInContainer`, `IsBreakableType`, `IsFlammableType`, `FindNonIgnoredObjAt`, `SearchObj`, `CmdLook`, `HasSupportAt`, `IsPushBlocked`, `CmdMove`, `FailsDexCheck`, `FailsStrCheck`, `FailsIntCheck`, `UseTorch`, `UseLightSource`, `UseGrinder`, `UseBell`, `UseHammer`, `IsBridgeEndTile`, `UseFishingPole`, `UseDrink`, `CanLeaveVehicleAt`, `UseVehicle`, `UseFood`, `IsNotUsableInVehicle`, `LoadFlintlock`, `UseShovel`, `UseClay`, `UseHeatSource`, `UseKnife`, `FireBurnAt`, `FireSpread`, `FireSpreadQ1`, `UseTar`, `UseBucketOfWater`, `UseBucket`, `UseClothStrip`, `UseSieve`, `UseBandage`, `UseTree`, `UseBeanPlant`, `UseCornPlant`, `UseYuccaPlant`, `UseSkeleton`, `UseLoom`, `UseStatueHead`, `UseHeadlessStatue`, `UseGem`, `UseWater`, `ToggleDoor`, `UseTurtleBait`, `MountTurtle`, `DismountTurtle`, `UseTurtle`, `UseGunpowder`, `ReadJimmysNotes`, `Flash`, `UseCamera`, `UseFlashPowder`, `UseRope`, `UseDoor`, `UseYunapotliDoors`, `PlayDrum`, `UsePlachta`, `UseFire`, `UseHealing`, `UseMachine`, `UseSkin`, `UseCrystal`
- `SRC/object.c`: `OBJ_getHead`, `OBJ_FindTypeAt`, `OBJ_GetHolderNPC`, `OBJ_FindNPCAt`, `OBJ_MoveCreatureParts`, `OBJ_DeleteCreatureParts`, `OBJ_SetInvObj`, `OBJ_GetCount`, `GiveObj`, `TakeObj`, `TestObj`, `TransferObj`
- `SRC/rest.c`: `IsEdible`, `TryEatExclusive`, `TryEat`, `REST_FoesNear`, `REST_OthersNear`, `REST_LevelUp`, `REST_Command`
- `SRC/spell.c`: `SPELL_CountCarried`, `OBJ_FindInContainer`, `SPELL_ReviveNPC`
- `SRC/status.c`: `STAT_InvenScrollDown`, `STAT_InvenScrollUp`, `STAT_FindEquipSlot`, `STAT_FindEquipSlotByType`, `STAT_Unready`
- `SRC/talkdr.c`: `FindPartyMemberWithObj`, `TALK_ResolveAddress`, `TALK_Event`
- `SRC/visible.c`: `VIS_IsInViewSquare`

## SAVAGE.EXE's sources

| File | Functions run | Lines run |
|---|---|---|
| `SRC_S/LIB/HEAP.C` | 8 of 9 (88%) | 101 of 162 (62%) |
| `SRC_S/LIB/HEAPFREE.C` | 1 of 2 (50%) | 5 of 11 (45%) |
| `SRC_S/LIB/LIBOPEN.C` | 2 of 2 (100%) | 30 of 41 (73%) |
| `SRC_S/LIB/LIBREAD.C` | 1 of 1 (100%) | 9 of 9 (100%) |
| `SRC_S/LIB/LIBSEEK.C` | 1 of 1 (100%) | 12 of 17 (70%) |
| `SRC_S/LIB/LIBSIZE.C` | 1 of 1 (100%) | 12 of 15 (80%) |
| `SRC_S/LIB/LZC.C` | 3 of 3 (100%) | 60 of 88 (68%) |
| `SRC_S/LIB/MEMORY.C` | 6 of 7 (85%) | 36 of 56 (64%) |
| `SRC_S/LIB/screen.c` | 2 of 2 (100%) | 23 of 55 (41%) |
| `SRC_S/LIB/surface.c` | 1 of 2 (50%) | 23 of 84 (27%) |
| `SRC_S/LIB/tmdrv.c` | 2 of 2 (100%) | 43 of 43 (100%) |
| `SRC_S/main.c` | 39 of 45 (86%) | 701 of 1070 (65%) |
| `SRC_S/music.c` | 28 of 35 (80%) | 416 of 587 (70%) |
| `SRC_S/OSILIB/FADEIN.C` | 1 of 1 (100%) | 21 of 29 (72%) |
| `SRC_S/OSILIB/FADEOUT.C` | 1 of 1 (100%) | 19 of 25 (76%) |
| `SRC_S/OSILIB/FADESTEP.C` | 1 of 1 (100%) | 31 of 38 (81%) |
| `SRC_S/OSILIB/PALSAVE.C` | 0 of 2 (0%) | 0 of 12 (0%) |
| `SRC_S/OSILIB/PALUSED.C` | 1 of 1 (100%) | 8 of 8 (100%) |
| `SRC_S/OSILIB/SHPEDGE.C` | 1 of 1 (100%) | 3 of 3 (100%) |
| `SRC_S/OSILIB/SHPHIGH.C` | 0 of 1 (0%) | 0 of 6 (0%) |
| `SRC_S/OSILIB/TXTPRINT.C` | 4 of 5 (80%) | 27 of 41 (65%) |
| `SRC_S/OSILIB/VMODE.C` | 1 of 4 (25%) | 11 of 32 (34%) |
| `SRC_S/sprites.c` | 0 of 2 (0%) | 0 of 16 (0%) |
| `SRC_S/title.c` | 0 of 12 (0%) | 0 of 226 (0%) |

### Never run

- `SRC_S/LIB/HEAP.C`: `HEAP_allocTop`
- `SRC_S/LIB/HEAPFREE.C`: `HEAP_totalFree`
- `SRC_S/LIB/MEMORY.C`: `MEM_totalFree`
- `SRC_S/LIB/surface.c`: `S_SurfaceSize`
- `SRC_S/main.c`: `S_CritErrHandler`, `S_Wait`, `S_Fatal`, `S_SkipIntro`, `S_Intro`, `S_IntroEnd`
- `SRC_S/music.c`: `SetSoundParam`, `SfxStop`, `StopSound`, `StopAllSounds`, `WaitMusicFlags`, `SetMusicVolume`, `SetMusicOn`
- `SRC_S/OSILIB/PALSAVE.C`: `S_PAL_save`, `S_PAL_restore`
- `SRC_S/OSILIB/SHPHIGH.C`: `S_SHP_height`
- `SRC_S/OSILIB/TXTPRINT.C`: `S_TXT_sappend`
- `SRC_S/OSILIB/VMODE.C`: `S_PAL_alloc`, `S_PAL_free`, `S_PAL_dump`
- `SRC_S/sprites.c`: `S_ClearSprites`, `S_DrawSprites`
- `SRC_S/title.c`: `S_Show`, `S_DrawBackground`, `S_TitleFadeIn`, `S_LettersChange`, `S_PlaySunFrames`, `S_DrawMountains`, `S_LettersFlyApart`, `S_MountainsRise`, `S_TitleSparkles`, `S_TitleSpeed`, `S_LoadShape`, `S_PlayTitle`

## The port's own C

| File | Functions run | Lines run |
|---|---|---|
| `port/game/journey.c` | 2 of 6 (33%) | 11 of 83 (13%) |
| `port/game/rpport.c` | 24 of 32 (75%) | 241 of 269 (89%) |
| `port/gfx/mcga.c` | 60 of 70 (85%) | 551 of 671 (82%) |
| `port/gfx/vgadac.c` | 4 of 4 (100%) | 11 of 11 (100%) |
| `port/savage/keep/stu_port_savage_osilib_calibdrv.c` | 1 of 1 (100%) | 11 of 11 (100%) |
| `port/savage/keep/stu_port_savage_osilib_events.c` | 1 of 1 (100%) | 35 of 35 (100%) |
| `port/savage/keep/stu_port_savage_osilib_hw.c` | 1 of 1 (100%) | 7 of 7 (100%) |
| `port/savage/keep/stu_port_savage_osilib_keyb.c` | 1 of 1 (100%) | 4 of 4 (100%) |
| `port/savage/keep/stu_port_savage_osilib_mouse.c` | 1 of 1 (100%) | 12 of 12 (100%) |
| `port/savage/keep/stu_port_savage_osilib_random.c` | 1 of 1 (100%) | 3 of 3 (100%) |
| `port/savage/keep/stu_port_savage_osilib_text.c` | 1 of 1 (100%) | 25 of 25 (100%) |
| `port/savage/keep/stu_src_s_drvdata.c` | 1 of 1 (100%) | 5 of 5 (100%) |
| `port/savage/keep/stu_src_s_main.c` | 1 of 1 (100%) | 42 of 42 (100%) |
| `port/savage/keep/stu_src_s_osilib_fadestep.c` | 1 of 1 (100%) | 3 of 3 (100%) |
| `port/savage/keep/stu_src_s_osilib_vmode.c` | 1 of 1 (100%) | 6 of 6 (100%) |
| `port/savage/keep/stu_src_s_sprites.c` | 1 of 1 (100%) | 3 of 3 (100%) |
| `port/savage/keep/stu_src_s_title.c` | 1 of 1 (100%) | 5 of 5 (100%) |
| `port/savage/osilib/calibdrv.c` | 3 of 3 (100%) | 39 of 45 (86%) |
| `port/savage/osilib/doswrite.c` | 1 of 2 (50%) | 13 of 39 (33%) |
| `port/savage/osilib/events.c` | 0 of 32 (0%) | 0 of 361 (0%) |
| `port/savage/osilib/hw.c` | 8 of 11 (72%) | 31 of 69 (44%) |
| `port/savage/osilib/keyb.c` | 0 of 9 (0%) | 0 of 72 (0%) |
| `port/savage/osilib/mouse.c` | 0 of 11 (0%) | 0 of 128 (0%) |
| `port/savage/osilib/random.c` | 3 of 3 (100%) | 13 of 13 (100%) |
| `port/savage/osilib/shape.c` | 1 of 4 (25%) | 14 of 33 (42%) |
| `port/savage/osilib/sosi.h` | 2 of 4 (50%) | 7 of 13 (53%) |
| `port/savage/osilib/text.c` | 15 of 22 (68%) | 97 of 188 (51%) |
| `port/savage/osilib/video.c` | 3 of 5 (60%) | 19 of 27 (70%) |
| `port/savage/skeep.c` | 1 of 1 (100%) | 15 of 15 (100%) |
| `port/savage/srun.c` | 13 of 21 (61%) | 75 of 133 (56%) |
| `port/savage/supertm.c` | 1 of 140 (0%) | 3 of 6709 (0%) |
| `port/savage/tm.c` | 46 of 64 (71%) | 403 of 603 (66%) |
| `port/sys/blackbox.c` | 4 of 17 (23%) | 13 of 122 (10%) |
| `port/sys/jrnfile.c` | 2 of 4 (50%) | 9 of 22 (40%) |
| `port/sys/portmain.c` | 9 of 26 (34%) | 183 of 298 (61%) |

### Never run

- `port/game/journey.c`: `se_journey_open`, `put_line`, `begin`, `leader`
- `port/game/rpport.c`: `cheat_scripted`, `bc_open_host`, `vga_plane`, `vga_reg_crtc`, `vga_get_dac`, `port_rand_seed`, `se_rp_set_record`, `se_rp_set_blackbox`
- `port/gfx/mcga.c`: `mcga_segment`, `GRDRV_18`, `GRDRV_1B`, `GRDRV_21`, `GRDRV_24`, `GRDRV_27`, `GRDRV_3C`, `GRDRV_3F`, `tri`, `GRDRV_4E`
- `port/savage/osilib/doswrite.c`: `seg_add`
- `port/savage/osilib/events.c`: `S_EvtNoCallback`, `EvtIret`, `EvtDebugStub`, `EvtDebugMark`, `EvtReadClock`, `EvtInstall`, `EvtUninstall`, `EvtSetRate`, `EvtMouseInit`, `EvtMouseFree`, `EvtQueue`, `EvtPollMouse`, `EvtTimerHandler`, `EvtCheckKeys`, `EvtFillScreen`, `EvtKeyCallback`, `EvtFlush`, `EvtQueueHeldKeys`, `EvtFind`, `EvtPeek`, `EvtTake`, `EvtDiscard`, `EvtPending`, `checkAltX`, `S_EvtCheckAltX`, `EvtUpdate`, `EvtSetMousePos`, `EvtSetTickCallback`, `EvtSetAltXCallback`, `EvtSetPeriodicCallback`, `EvtGetMousePos`, `EVT_get`
- `port/savage/osilib/hw.c`: `sosi_int33`, `sosi_bioskey`, `sosi_reboot`
- `port/savage/osilib/keyb.c`: `flushBios`, `KEYB_nullCallback`, `S_KeyboardInstall`, `S_KeyboardClear`, `S_KeyboardClearAll`, `S_KeyboardRemove`, `S_KeyboardSetCallback`, `KEYB_interrupt`, `KEYB_vector`
- `port/savage/osilib/mouse.c`: `no_mouse`, `int33`, `drivers_busy`, `MOUSE_init`, `MOUSE_serve`, `MOUSE_show`, `MOUSE_hide`, `MOUSE_restoreBG`, `MOUSE_saveBG`, `MOUSE_clamp`, `MOUSE_draw`
- `port/savage/osilib/shape.c`: `SHP_count`, `SHP_size`, `SHP_maxSize`
- `port/savage/osilib/sosi.h`: `s_rd16`, `s_wr16`
- `port/savage/osilib/text.c`: `TXT_copyLine`, `TXT_clearLine`, `TXT_scrollUp1`, `TXT_scrollUp`, `TXT_lineCenter`, `TXT_lineRight`, `TXT_lineFull`
- `port/savage/osilib/video.c`: `VID_inRetrace`, `sosi_vsync_poll`
- `port/savage/srun.c`: `take_key`, `hardretn`, `sound`, `nosound`, `ltoa`, `ultoa`, `strupr`, `execv`
- `port/savage/supertm.c`: `cs8`, `cs16`, `cs8w`, `cs16w`, `lo`, `hi`, `setlo`, `sethi`, `cseg`, `aseg`, `rb`, `rw`, `wb`, `line_of`, `ssr16`, `div_fault`, `div8`, `div16`, `mul16`, `mid16`, `movs`, `stos`, `movs_back`, `stos_back`, `skip_run`, `unpack`, `setup`, `bb_shrink0`, `bb_shrink90`, `bb_grow0`, `bb_grow90`, `rot_shrink_prep`, `rot_grow_prep`, `rmul`, `bb_rot`, `bbox`, `outside`, `run_shrink`, `clipnum`, `run_shrink_clip`, `rows_shrink`, `rows_shrink_clip`, `draw_shrink0`, `run_grow`, `run_grow_clip`, `rows_grow`, `rows_grow_clip`, `draw_grow0`, `draw_plain`, `run_shrink90`, `run_shrink90_clip`, `scan_row`, `rows_shrink90`, `rows_shrink90_clip`, `draw_shrink90`, `run_grow90`, `run_grow90_clip`, `cols_grow90`, `cols_grow90_clip`, `draw_grow90`, `lstep_y`, `lput`, `addc`, `cnt_out`, `line_u0`, `line_c0`, `line_u2`, `line_c2`, `line`, `run_rot_shrink`, `rclipdiv`, `radv`, `run_rot_shrink_clip`, `rows_rot_shrink`, `draw_rot_shrink`, `gpush`, `gpop`, `zs8`, `zs16`, `add8`, `add16`, `sub8`, `sub16`, `logic8`, `logic16`, `inc8`, `inc16`, `dec8`, `dec16`, `neg16`, `shr8`, `shr16`, `shl16`, `rcl16`, `mul_16`, `stosw2`, `cs_value`, `g3EA3`, `g4023`, `g5FBF`, `g60D3`, `g411F`, `g4298`, `g4424`, `g4C0E`, `g5CC1`, `g5E40`, `g61F0`, `g696C`, `g4172`, `g41FE`, `g42EF`, `g438A`, `g4514`, `g4877`, `g4CFA`, `g5038`, `g5D16`, `g5DA4`, `g5E95`, `g5F23`, `g62E1`, `g65D2`, `g69E2`, `g6DB7`, `grow_row`, `grow_run`, `draw_rot_grow`, `call_run`, `unimplemented`, `stuck`, `flush`, `map_shape`, `STM_02`, `rect`, `STM_04`, `STM_06`, `STM_08`, `STM_0A`
- `port/savage/tm.c`: `the_cs`, `tm_segment`, `TM_04`, `TM_06`, `unpack32`, `TM_32`, `save_restore`, `TM_10`, `TM_12`, `hline`, `vline`, `TM_26`, `not_ported`, `TM_1E`, `TM_20`, `TM_22`, `TM_28`, `TM_2A`
- `port/sys/blackbox.c`: `bb_enabled`, `bb_recording`, `bb_name`, `add_rec`, `cmp_desc`, `prune`, `find_ci`, `path_ci`, `stage_savegame`, `on_fault`, `exec_self`, `is_args_opt`, `bb_restart_game`
- `port/sys/jrnfile.c`: `open_self`, `build_id`
- `port/sys/portmain.c`: `se_game_home`, `write_screenshot`, `bios_word`, `usage`, `session_is_replaying`, `session_is_recording`, `session_status`, `session_recordings`, `session_play_recording`, `session_take_over`, `session_replay_speed`, `session_set_replay_speed`, `session_apply_settings`, `session_can_start_new_game`, `session_new_game`, `stop_here`, `overlay_idle`

## The shared runtime

| File | Functions run | Lines run |
|---|---|---|
| `runtime/platform/hostfs.c` | 5 of 12 (41%) | 18 of 71 (25%) |
| `runtime/platform/sdl2/plat_sdl2.c` | 20 of 47 (42%) | 68 of 387 (17%) |
| `runtime/platform/speaker.c` | 0 of 6 (0%) | 0 of 71 (0%) |
| `runtime/sys/borland.c` | 1 of 3 (33%) | 5 of 11 (45%) |
| `runtime/sys/dosfs.c` | 35 of 41 (85%) | 325 of 417 (77%) |
| `runtime/sys/dosmem.c` | 13 of 14 (92%) | 83 of 116 (71%) |
| `runtime/sys/rtfixes.c` | 6 of 10 (60%) | 40 of 81 (49%) |
| `runtime/ui/overlay.c` | 3 of 20 (15%) | 10 of 307 (3%) |
| `runtime/ui/settings.c` | 3 of 4 (75%) | 26 of 53 (49%) |
| `runtime/wou/dosfile.c` | 5 of 8 (62%) | 32 of 71 (45%) |
| `runtime/wou/dosint.c` | 19 of 25 (76%) | 153 of 263 (58%) |
| `runtime/wou/ems.c` | 32 of 39 (82%) | 270 of 362 (74%) |
| `runtime/wou/farptr.c` | 3 of 4 (75%) | 9 of 16 (56%) |
| `runtime/wou/kbd.c` | 6 of 7 (85%) | 42 of 58 (72%) |
| `runtime/wou/lzw.c` | 5 of 5 (100%) | 93 of 97 (95%) |
| `runtime/wou/mouse.c` | 12 of 15 (80%) | 95 of 130 (73%) |
| `runtime/wou/osi.c` | 12 of 18 (66%) | 63 of 148 (42%) |
| `runtime/wou/pit.c` | 12 of 15 (80%) | 81 of 97 (83%) |
| `runtime/wou/rand.c` | 6 of 9 (66%) | 34 of 45 (75%) |
| `runtime/wou/strax.c` | 30 of 41 (73%) | 307 of 414 (74%) |
| `runtime/wou/timer.c` | 7 of 23 (30%) | 43 of 126 (34%) |
| `runtime/wou/video.c` | 4 of 9 (44%) | 11 of 81 (13%) |
| `runtime/wou/wou.c` | 1 of 1 (100%) | 8 of 8 (100%) |

### Never run

- `runtime/platform/hostfs.c`: `hostfs_list`, `hostfs_copy_file`, `copy_one`, `hostfs_copy_tree`, `remove_one`, `hostfs_remove_tree`, `hostfs_temp_dir`
- `runtime/platform/sdl2/plat_sdl2.c`: `plat_message`, `plat_fatal`, `audio_cb`, `plat_speaker_pit`, `plat_speaker`, `make_window`, `plat_apply_config`, `picture_rect`, `present`, `plat_video_frame`, `plat_video_capture`, `scan_of`, `ascii_of`, `bios_word`, `push_key`, `plat_push_key`, `plat_key_get`, `plat_key_shift`, `update_shift`, `plat_test_mouse`, `plat_set_mouse`, `plat_mouse_state`, `set_mouse_from_window`, `plat_clock_pause`, `plat_mouse_raw`, `plat_base_dir`, `plat_choose_folder`
- `runtime/platform/speaker.c`: `speaker_reset`, `speaker_event`, `half_ns`, `set_state`, `run`, `speaker_render`
- `runtime/sys/borland.c`: `port_rand`, `port_srand`
- `runtime/sys/dosfs.c`: `host_mkdir`, `host_copy`, `dosfs_shutdown`, `copy_up`, `dosfs_host_path`, `dosfs_canonical`
- `runtime/sys/dosmem.c`: `dos_free_paragraphs`
- `runtime/sys/rtfixes.c`: `fixes_kind_mask`, `fixes_info`, `fixes_list`, `fixes_from_recording`
- `runtime/ui/overlay.c`: `tab_width`, `overlay_is_open`, `key_hook`, `nearest`, `prepare_colours`, `put_char`, `put_text`, `fill`, `saved_flags`, `save_flags`, `flag_rows`, `build_rows`, `change`, `draw`, `handle_key`, `handle_click`, `overlay_run_modal`
- `runtime/ui/settings.c`: `clampi`
- `runtime/wou/dosfile.c`: `DOS_defaultHandler`, `DOS_create`, `DOS_write`
- `runtime/wou/dosint.c`: `log_once`, `dos_date_live`, `intdosx`, `bdos`, `dos_exit`, `dos_divide_error`
- `runtime/wou/ems.c`: `ems_mapped_dword`, `EMS_virtualPtr`, `EMS_mappedPtr`, `EMS_split`, `EMS_free`, `EMS_largestFree`, `EMS_next`
- `runtime/wou/farptr.c`: `MemMove`
- `runtime/wou/kbd.c`: `osi_kbd_translate`
- `runtime/wou/mouse.c`: `wou_mouse_poll`, `MOUSE_0297`, `MOUSE_02CF`
- `runtime/wou/osi.c`: `osi_null_callback`, `OSI_callback`, `call_handler`, `OSI_Read`, `OSI_copy`, `OSI_memory`
- `runtime/wou/pit.c`: `UnhookVector`, `LoopDelay`, `wou_timer_divisor`
- `runtime/wou/rand.c`: `OSI_Rand`, `osi_seed_from_time`, `OSI_timeSeed`
- `runtime/wou/strax.c`: `audio_tick`, `play_due`, `render`, `video_write`, `strax_video_begin`, `strax_video_render`, `strax_set_volume`, `strax_state`, `trace_call`, `STRAX_setPort`, `STRAX_pitchBend`
- `runtime/wou/timer.c`: `raw_ticks`, `tick_start_ms`, `osi_replay_speed`, `osi_ticks_live`, `osi_ticks`, `pace_to`, `osi_wait_tick`, `OSI_delay_init`, `OSI_delay_clean`, `OSI_delay`, `osi_loop_ns`, `osi_spin_loops`, `osi_video_ticks`, `osi_video_part`, `osi_cxax_loops`, `OSI_sDelay`
- `runtime/wou/video.c`: `ffmpeg`, `video_open`, `audio_to`, `write_frame`, `clock_to`
