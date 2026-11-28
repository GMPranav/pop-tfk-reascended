/* The debug and test switches. Every PC_* environment variable the port knows is read once, before main() runs, into a table
   that is never written again, so any thread may look at it. A field is null when its variable is not set, else it points to the
   value. To add a switch, add a line below and read it as pc_env->name. docs/DECOMP.md describes what the switches do. */
#ifndef PC_ENV_H
#define PC_ENV_H

/* X(field, "VARIABLE"), grouped by the first source file that reads it */
// clang-format off
#define PC_ENV_LIST(X)                                                                                                                   \
    /* arm7.c */                                                                                                                         \
    X(rtc, "PC_RTC") X(save, "PC_SAVE") X(trace_snd, "PC_TRACE_SND") X(trace_ipc, "PC_TRACE_IPC") X(trace_touch, "PC_TRACE_TOUCH")       \
    /* bios.c */                                                                                                                         \
    X(trace_vw, "PC_TRACE_VW")                                                                                                           \
    /* card.c */                                                                                                                         \
    X(trace_card, "PC_TRACE_CARD")                                                                                                       \
    /* control.c */                                                                                                                      \
    X(trace_heropos, "PC_TRACE_HEROPOS") X(trace_action, "PC_TRACE_ACTION") X(period, "PC_PERIOD")                                       \
    X(nokeycontrol, "PC_NOKEYCONTROL")                                                                                                   \
    /* debug.c */                                                                                                                        \
    X(hero_dump, "PC_HERO_DUMP") X(trace_hero, "PC_TRACE_HERO") X(diag, "PC_DIAG") X(trace_tick, "PC_TRACE_TICK")                        \
    X(trace_tp, "PC_TRACE_TP") X(trace_tm, "PC_TRACE_TM") X(trace_persp, "PC_TRACE_PERSP")                            \
    X(trace_fs, "PC_TRACE_FS")                                                                                                           \
    /* gfx2d.c */                                                                                                                        \
    X(widedbg, "PC_WIDEDBG") X(perf, "PC_PERF") X(trace_blend, "PC_TRACE_BLEND") X(notext, "PC_NOTEXT") X(bgmask, "PC_BGMASK")           \
    X(trace_spr, "PC_TRACE_SPR") X(overlay, "PC_OVERLAY")                                                                                \
    /* glr.c */                                                                                                                          \
    X(shadowpassmode, "PC_SHADOWPASSMODE") X(shadowalways, "PC_SHADOWALWAYS") X(shadownodepth, "PC_SHADOWNODEPTH")                       \
    X(shadownostencil, "PC_SHADOWNOSTENCIL") X(aodebug, "PC_AODEBUG") X(glinfo, "PC_GLINFO")                                             \
    /* gx.c */                                                                                                                           \
    X(render3d, "PC_RENDER3D") X(nohdtex, "PC_NOHDTEX") X(hdcolor, "PC_HDCOLOR") X(trace_texm, "PC_TRACE_TEXM")                          \
    X(trace_proj, "PC_TRACE_PROJ") X(trace_red, "PC_TRACE_RED") X(capture, "PC_CAPTURE") X(trace_hdmiss, "PC_TRACE_HDMISS")              \
    X(nointerp, "PC_NOINTERP") X(trace_tickseq, "PC_TRACE_TICKSEQ") X(gemglow, "PC_GEMGLOW") X(testglow, "PC_TESTGLOW")                  \
    X(survey, "PC_SURVEY") X(trace_material, "PC_TRACE_MATERIAL") X(suncam, "PC_SUNCAM") X(trace_sundir, "PC_TRACE_SUNDIR")              \
    X(shadowview, "PC_SHADOWVIEW") X(trace_sun, "PC_TRACE_SUN") X(light, "PC_LIGHT") X(ao, "PC_AO") X(aoradius, "PC_AORADIUS")           \
    X(aa, "PC_AA") X(baked, "PC_BAKED") X(shadow, "PC_SHADOW") X(trace_depth, "PC_TRACE_DEPTH") X(nolaser, "PC_NOLASER")                 \
    X(trace_transl, "PC_TRACE_TRANSL") X(skiptex, "PC_SKIPTEX") X(noshadow, "PC_NOSHADOW") X(shadowdebug, "PC_SHADOWDEBUG")              \
    X(shadowdebug2, "PC_SHADOWDEBUG2") X(trace_gem, "PC_TRACE_GEM") X(noportal, "PC_NOPORTAL") X(nogemglow, "PC_NOGEMGLOW")              \
    X(glcompare, "PC_GLCOMPARE") X(gldump, "PC_GLDUMP") X(swrender, "PC_SWRENDER") X(dumpframe, "PC_DUMPFRAME")                          \
    X(polylog, "PC_POLYLOG") X(gxdump, "PC_GXDUMP") X(gxstat, "PC_GXSTAT") X(interp_t, "PC_INTERP_T") X(dump_mf, "PC_DUMP_MF")           \
    X(trace_mf, "PC_TRACE_MF") X(trace_swap, "PC_TRACE_SWAP") X(onlytg, "PC_ONLYTG") X(onlytex, "PC_ONLYTEX") X(onlyy, "PC_ONLYY")       \
    X(trace_phase, "PC_TRACE_PHASE") X(dumpswapring, "PC_DUMPSWAPRING") X(trace_pos, "PC_TRACE_POS")                                     \
    /* input.c */                                                                                                                        \
    X(script, "PC_SCRIPT") X(touch, "PC_TOUCH") X(move, "PC_MOVE")                                                                       \
    /* io.c */                                                                                                                           \
    X(timescale, "PC_TIMESCALE") X(trace_tmr, "PC_TRACE_TMR") X(trace_math, "PC_TRACE_MATH") X(trace_irqreg, "PC_TRACE_IRQREG")          \
    X(trap_bad, "PC_TRAP_BAD") X(dump, "PC_DUMP") X(dumpfile, "PC_DUMPFILE") X(dumplen, "PC_DUMPLEN")                                    \
    /* layout.c */                                                                                                                       \
    X(screenmode, "PC_SCREENMODE") X(wide_experimental, "PC_WIDE_EXPERIMENTAL")                                                          \
    /* main.c */                                                                                                                         \
    X(profile, "PC_PROFILE") X(shots, "PC_SHOTS") X(shotdir, "PC_SHOTDIR") X(stop_frame, "PC_STOP_FRAME") X(gamedir, "PC_GAMEDIR")       \
    X(det, "PC_DET") X(watchr, "PC_WATCHR") X(watch, "PC_WATCH") X(trace_fn, "PC_TRACE_FN") X(headless, "PC_HEADLESS")                   \
    X(fakeaudio, "PC_FAKEAUDIO") X(secs, "PC_SECS") X(vramdump, "PC_VRAMDUMP") X(threads, "PC_THREADS") X(oamdump, "PC_OAMDUMP")         \
    X(shot, "PC_SHOT") X(dumpring, "PC_DUMPRING") X(ring_file, "PC_RING_FILE")                                                           \
    /* mem.c */                                                                                                                          \
    X(watchr16, "PC_WATCHR16") X(watchr_log, "PC_WATCHR_LOG") X(watchr_from, "PC_WATCHR_FROM") X(render_all, "PC_RENDER_ALL")            \
    X(watchw, "PC_WATCHW") X(watchw_log, "PC_WATCHW_LOG") X(watchw_from, "PC_WATCHW_FROM") X(watchw_nz, "PC_WATCHW_NZ")                  \
    /* os_irq.c */                                                                                                                       \
    X(trace_irq, "PC_TRACE_IRQ") X(slowdown, "PC_SLOWDOWN") X(ring_frames, "PC_RING_FRAMES")                                             \
    /* os_thread.c */                                                                                                                    \
    X(trace_os, "PC_TRACE_OS")                                                                                                           \
    /* rt_core.c */                                                                                                                      \
    X(trace_jump, "PC_TRACE_JUMP")                                                                                                       \
    /* sound.c */                                                                                                                        \
    X(remaster, "PC_REMASTER") X(audio_denoise, "PC_AUDIO_DENOISE") X(audio_width, "PC_AUDIO_WIDTH")                                     \
    X(audio_reverb, "PC_AUDIO_REVERB") X(audio_bright, "PC_AUDIO_BRIGHT") X(trace_hd, "PC_TRACE_HD")                                     \
    X(trace_notes, "PC_TRACE_NOTES") X(trace_seq, "PC_TRACE_SEQ") X(trace_stream, "PC_TRACE_STREAM") X(nodirect, "PC_NODIRECT")          \
    X(streamdump, "PC_STREAMDUMP") X(pcm, "PC_PCM") X(trace_mix, "PC_TRACE_MIX") X(trace_audio, "PC_TRACE_AUDIO")                        \
    X(pcm_dev, "PC_PCM_DEV")                                                                                                             \
    /* sprite_override.c */                                                                                                              \
    X(trace_sprite, "PC_TRACE_SPRITE") X(no_sprite_override, "PC_NO_SPRITE_OVERRIDE") X(dump_sprites, "PC_DUMP_SPRITES")                 \
    /* textrun.c */                                                                                                                      \
    X(trace_text, "PC_TRACE_TEXT")                                                                                                       \
    /* widescreen.c */                                                                                                                   \
    X(nopersp, "PC_NOPERSP") X(testaspect, "PC_TESTASPECT") X(testfov, "PC_TESTFOV") X(trace_rect, "PC_TRACE_RECT")                      \
    /* window.c */                                                                                                                       \
    X(noaudio, "PC_NOAUDIO")
// clang-format on

typedef struct {
#define PC_ENV_FIELD(field, variable) const char *field;
    PC_ENV_LIST(PC_ENV_FIELD)
#undef PC_ENV_FIELD
} PcEnv;

extern const PcEnv *const pc_env;

#endif
