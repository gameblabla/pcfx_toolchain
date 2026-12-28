# Task: CD music is fine in the emulator, mostly silent on the console

My PC-FX game plays CD-DA music (disc: track 1 warning, track 2 data, tracks 3 to 14 music). In the emulator every track
plays. On my console, from a CD-R, the title track sometimes plays; after a stage has loaded there is usually no music at all,
and once the previous track went on instead. When the boss track is asked for, the picture stands still for a second or more.

```c
static void cdda_cmd(u8 op, u8 mode, u8 track)
{
    u8 cdb[10] = { op, mode, (u8)((track / 10) << 4 | (track % 10)), 0, 0, 0, 0, 0, 0, 0x80 };
    eris_scsi_command(cdb, 10);
    short_delay();                      /* 0x800 loops */
    g_status = eris_scsi_status();
}

void music_play(u8 track)
{
    int i;
    for (i = 0; i < 4; i++) {
        cdda_cmd(0xD8, 0, track);       /* start */
        cdda_cmd(0xD9, 4, track + 1);   /* end, loop */
        if (g_status == 0) break;       /* else try again */
    }
    eris_cdda_set_volume(63, 63);
}

void stage_start(int n)
{
    irq_disable();
    eris_cd_read(stage_lba[n], stage_buf, stage_size[n]);
    music_play(3 + n);
    irq_enable();
}
```

I was going to make `short_delay` longer and raise the retries to 20. Is that right? Give me code that works on the console
and does not stop the game, and tell me how to check it.
