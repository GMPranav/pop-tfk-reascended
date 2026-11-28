/* The "virtual ARM7": the DS has a second CPU that owns the clock, touch screen, sound hardware, Wi-Fi, power management...
   The ARM9 talks to it through the PXI protocol on the IPC FIFO: a 32 bit word = tag (bits 0-4) | error (bit 5) | data (bits 6-31).
   Here each tag gets a small host service that answers like the real ARM7 firmware did. Replies go to the receive FIFO and raise
   the "IPC receive FIFO not empty" interrupt, which runs the SDK's own PXI dispatcher (lifted code) in the game. */
#include "pc.h"
#include "pc_input.h"
#include <direct.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

enum { PXI_TAG_SOUND = 7, PXI_TAG_CARD = 11, PXI_TAG_TOUCHPANEL = 6, PXI_TAG_RTC = 5 };

#define RECV_MAX 64
static uint32_t recv_q[RECV_MAX];
static int recv_head, recv_n;

#include <pthread.h>
static pthread_mutex_t q_mtx = PTHREAD_MUTEX_INITIALIZER, alarm_mtx = PTHREAD_MUTEX_INITIALIZER; /* the clock thread fires sound alarms */
int pc_ipc_recv_empty(void) {
    return recv_n == 0;
}
uint32_t pc_ipc_recv_pop(void) {
    pthread_mutex_lock(&q_mtx);
    uint32_t w = 0;
    if (recv_n) {
        w = recv_q[recv_head];
        recv_head = (recv_head + 1) % RECV_MAX;
        recv_n--;
    }
    pthread_mutex_unlock(&q_mtx);
    return w;
}
static void reply_err(uint32_t tag, uint32_t data, uint32_t err) {
    pthread_mutex_lock(&q_mtx);
    if (recv_n < RECV_MAX)
        recv_q[(recv_head + recv_n++) % RECV_MAX] = tag | (err << 5) | (data << 6);
    pthread_mutex_unlock(&q_mtx);
    pc_irq_post(1u << 18); /* IPC receive FIFO not empty */
}

static void reply(uint32_t tag, uint32_t data) {
    reply_err(tag, data, 0);
}
static uint32_t bcd(uint32_t v) {
    return ((v / 10) << 4) | (v % 10);
}
static void rtc_fill_shared(void) {  /* the ARM7 mirrors the RTC into main RAM at 0x027ffde8 */
    const char *fixed = pc_env->rtc; /* PC_RTC=seconds: a fixed clock, so that deterministic runs (PC_DET) repeat exactly */
    time_t t = fixed ? (time_t)strtoll(fixed, 0, 10) : time(0);
    struct tm *tm = localtime(&t);
    uint32_t date = bcd(tm->tm_year % 100) | (bcd(tm->tm_mon + 1) << 8) | (bcd(tm->tm_mday) << 16) | ((uint32_t)tm->tm_wday << 24);
    uint32_t tim = bcd(tm->tm_hour) | (bcd(tm->tm_min) << 8) | (bcd(tm->tm_sec) << 16);
    rt_wr32(0x027ffde8, date);
    rt_wr32(0x027ffdec, tim);
}

/* Save data. The game uses a 512 byte EEPROM (type 0x901 in the command block). The store lives in a file (PC_SAVE, default
   "saves/tfk.sav" in the game folder) so progress survives restarts. Command block (RAM): +0 result, +4 type, +0x0c / +0x10 / +0x14 =
   source, destination, length: for a read source is the backup address and destination RAM; for program / verify source is RAM and
   destination the backup address. Request numbers follow the SDK: 6 read, 7 write, 8 program, 9 verify, 10-12 erase. */
#define BACKUP_SIZE 0x10000
static uint8_t backup[BACKUP_SIZE];
static int backup_ready;
static const char *backup_path(void) {
    static char buf[1200];
    if (pc_env->save)
        return pc_env->save;
    snprintf(buf, sizeof buf, "%s/saves", pc_game_dir);
#ifdef _WIN32
    { _mkdir(buf); }
#endif
    snprintf(buf, sizeof buf, "%s/saves/tfk.sav", pc_game_dir);
    return buf;
}
static void backup_load(void) {
    memset(backup, 0xff, sizeof backup);
    FILE *f = fopen(backup_path(), "rb");
    if (f) {
        size_t n = fread(backup, 1, sizeof backup, f);
        (void)n;
        fclose(f);
    }
    backup_ready = 1;
}
static void backup_save(void) {
    FILE *f = fopen(backup_path(), "wb");
    if (f) {
        fwrite(backup, 1, sizeof backup, f);
        fclose(f);
    }
}
static void card_backup_request(uint32_t req, uint32_t blk) {
    if (!backup_ready)
        backup_load();
    uint32_t a = rt_rd32(blk + 0x0c), b = rt_rd32(blk + 0x10), len = rt_rd32(blk + 0x14);
    uint32_t result = 0;
    switch (req) {
        case 2: break; /* identify: the expected type is accepted */
        case 6:        /* read: backup[a..] -> RAM b */
            if (a + len <= BACKUP_SIZE)
                pc_mem_write(b, backup + a, len);
            else
                result = 2;
            break;
        case 7:
        case 8: /* write / program: RAM a -> backup[b..] */
            if (b + len <= BACKUP_SIZE) {
                pc_mem_read(a, backup + b, len);
                backup_save();
            } else
                result = 2;
            break;
        case 9: /* verify: RAM a must equal backup[b..] */
            if (b + len <= BACKUP_SIZE) {
                for (uint32_t i = 0; i < len; i++)
                    if ((uint8_t)rt_rd8(a + i) != backup[b + i]) {
                        result = 1;
                        break;
                    }
            } else
                result = 2;
            break;
        case 10:
        case 11:
        case 12: /* erase page / sector / chip */
            if (req == 12)
                memset(backup, 0xff, sizeof backup);
            else if (b < BACKUP_SIZE)
                memset(backup + (b & ~0xffu), 0xff, 0x100);
            backup_save();
            break;
        default: fprintf(stderr, "[arm7] card: unhandled request %u\n", req); result = 3;
    }
    rt_wr32(blk, result);
}

/* Sound. The ARM9 sound library queues SNDCommand nodes { next, id, arg[4] } in main RAM and sends the head pointer to the ARM7
   (PXI tag 7). The ARM7 executes them and publishes progress in the shared work area: its first word is the "finished command tag"
   (number of command LISTS executed: the ARM9 keeps one reply slot per flush, so counting commands made it reclaim slots that
   were never filled and corrupted its command pool), which the ARM9 polls to reclaim command nodes. No audio is produced yet: commands are only counted,
   so the library never stalls and every player reports "not playing". 0x02137d20 holds the shared work pointer in this build. */
static uint32_t snd_finished;

/* Sound alarms: SND_SetupAlarm(alarm, tick, period, count). The game uses them as timers (for example "this effect has finished").
   When one fires the ARM7 sends the alarm word (arg0: alarm number | alarm id << 8) back on tag 7 and the SDK runs the handler
   registered by the game. Tick unit: OS ticks (SND_SetupAlarm goes through OS_SetPeriodicAlarm), 33513982 / 64 Hz; the stream ring buffer (1024 samples) is refilled in quarters, one per alarm period. */
#define SND_TICK_CYCLES 64u /* bus cycles (33.51 MHz) per sound alarm tick: alarms use OS ticks, 33513982 / 64 = 523657 Hz */
typedef struct {
    int active;
    uint32_t id;
    uint64_t tick, period, next;
} Alarm;
static Alarm alarms[16];
/* SND_COMMAND_SETUP_ALARM only stores the settings; START_TIMER (alarm mask) arms it, STOP_TIMER cancels it and bumps the id so late messages are ignored */
volatile uint32_t pc_sub_cycles; /* cycles into the current frame, advanced by the clock thread in quarter frames */
static uint64_t alarm_now(void) {
    return (uint64_t)pc_frame * 560190u + pc_sub_cycles;
}
static void alarm_setup(uint32_t no, uint32_t tick, uint32_t period, uint32_t id) {
    pthread_mutex_lock(&alarm_mtx);
    Alarm *a = &alarms[no & 15];
    a->active = 0;
    a->tick = tick;
    a->period = period;
    a->id = id & 255;
    pthread_mutex_unlock(&alarm_mtx);
}
static void alarm_start(uint32_t mask) {
    pthread_mutex_lock(&alarm_mtx);
    for (int i = 0; i < 16; i++)
        if (mask & (1u << i)) {
            Alarm *a = &alarms[i];
            a->active = 1;
            a->next = alarm_now() + a->tick * SND_TICK_CYCLES;
        }
    pthread_mutex_unlock(&alarm_mtx);
}
static void alarm_stop(uint32_t mask) {
    pthread_mutex_lock(&alarm_mtx);
    for (int i = 0; i < 16; i++)
        if ((mask & (1u << i)) && alarms[i].active) {
            alarms[i].active = 0;
            alarms[i].id = (alarms[i].id + 1) & 255;
        }
    pthread_mutex_unlock(&alarm_mtx);
}
/* called by the clock thread four times per frame (and once per frame from pc_arm7_tick): a stream refill that arrives a whole frame late
   would play stale data, so alarms get finer timing than the frame rate */
void pc_arm7_alarm_poll(void) {
    uint64_t now = alarm_now();
    pthread_mutex_lock(&alarm_mtx);
    for (int i = 0; i < 16; i++) {
        Alarm *a = &alarms[i];
        for (int rep = 0; rep < 8 && a->active && now >= a->next; rep++) { /* periods shorter than the poll interval fire several times */
            uint32_t word = (a->id << 8) | (uint32_t)i;
            reply(PXI_TAG_SOUND, word);
            if (pc_env->trace_snd)
                fprintf(stderr, "[snd] alarm %08x fires (frame %u)\n", word, pc_frame);
            if (a->period == 0)
                a->active = 0;
            else
                a->next += a->period * SND_TICK_CYCLES;
        }
    }
    pthread_mutex_unlock(&alarm_mtx);
}
void pc_arm7_tick(void) { /* once per frame */
    pc_snd_frame();
    pc_arm7_alarm_poll();
}

static void sound_commands(uint32_t head) {
    uint32_t n = 0, node = head;
    while (node && n < 4096) {
        {
            uint32_t args[4] = {rt_rd32(node + 8), rt_rd32(node + 12), rt_rd32(node + 16), rt_rd32(node + 20)};
            pc_snd_command(rt_rd32(node + 4), args);
        }
        {
            uint32_t cid = rt_rd32(node + 4);
            if (cid == 18)
                alarm_setup(rt_rd32(node + 8), rt_rd32(node + 12), rt_rd32(node + 16), rt_rd32(node + 20));
            else if (cid == 12)
                alarm_start(rt_rd32(node + 16));
            else if (cid == 13)
                alarm_stop(rt_rd32(node + 16));
        }
        if (pc_env->trace_snd)
            fprintf(stderr, "[snd] f%u cmd id %u args %08x %08x %08x %08x\n", pc_frame, rt_rd32(node + 4), rt_rd32(node + 8),
                    rt_rd32(node + 12), rt_rd32(node + 16), rt_rd32(node + 20));
        node = rt_rd32(node);
        n++;
    }
    snd_finished += 1;
    uint32_t shared = rt_rd32(0x02137d20);
    if (shared)
        rt_wr32(shared, snd_finished);
}

void pc_ipc_send(uint32_t word) {
    uint32_t tag = word & 31, data = word >> 6;
    if (pc_env->trace_ipc)
        fprintf(stderr, "[arm7] arm9 sent %08x (tag %u data %07x)\n", word, tag, data);
    switch (tag) {
        case PXI_TAG_RTC: {
            uint32_t cmd = (data >> 8) & 0x7f;
            rtc_fill_shared();
            reply(tag, (cmd << 8) | 0); /* result 0 = success */
            break;
        }
        case PXI_TAG_TOUCHPANEL: { /* TP library: every request is acknowledged as successful (data bit 24 = response, low byte 0 = ok) */
            uint32_t cmd = (data >> 8) & 0x7f;
            /* the ARM7 samples the stylus and leaves the raw reading in main RAM: x bits 0-11, y bits 12-23, touch bit 24, validity bits 25-26;
           the calibration written by main.c makes raw = pixel * 16 */
            PcInput in = pc_input_effective();
            uint32_t raw = in.touch_down ? ((uint32_t)(in.touch_x < 0     ? 0
                                                       : in.touch_x > 255 ? 255
                                                                          : in.touch_x) *
                                            16) |
                                               ((uint32_t)in.touch_y * 16 << 12) | (1u << 24)
                                         : 0;
            if (in.touch_down && pc_env->trace_touch)
                fprintf(stderr, "[touch] frame %u raw=%08x\n", pc_frame, raw);
            rt_wr16(0x027fffaa, raw & 0xffff);
            rt_wr16(0x027fffac, raw >> 16);
            reply(tag, 0x1000000u | (cmd << 8) | 0);
            break;
        }
        case PXI_TAG_SOUND:
            if (data)
                sound_commands(data);
            break;
        case PXI_TAG_CARD: { /* CARD library requests (backup memory = save data). word with err=1 starts/continues a request */
            static int expect_ptr;
            static uint32_t common_ptr;
            if (expect_ptr) {
                expect_ptr = 0;
                common_ptr = data;
                fprintf(stderr, "[arm7] card: command block at %08x\n", common_ptr);
                reply_err(tag, 0, 1);
                break;
            }
            if (data == 0) {
                expect_ptr = 1;
                break;
            } /* CARD_REQ_INIT: next word is the command block pointer */
            card_backup_request(data, common_ptr);
            reply_err(tag, 0, 1);
            break;
        }
        default: fprintf(stderr, "[arm7] unhandled PXI word %08x (tag %u data %07x) - no reply\n", word, tag, data);
    }
}
