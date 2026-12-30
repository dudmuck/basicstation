/*
 * --- Revised 3-Clause BSD License ---
 * Copyright Semtech Corporation 2022. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 *     * Redistributions of source code must retain the above copyright notice,
 *       this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright notice,
 *       this list of conditions and the following disclaimer in the documentation
 *       and/or other materials provided with the distribution.
 *     * Neither the name of the Semtech corporation nor the names of its
 *       contributors may be used to endorse or promote products derived from this
 *       software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL SEMTECH CORPORATION. BE LIABLE FOR ANY DIRECT,
 * INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
 * BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
 * LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
 * ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

// Replaces libloragw by a radio behind a unix domain socket: a program that receives and sends with an SDR.
//
// - LORAGW_SPI (parameter device in station.conf) is the path of its socket.
// - lgw_start passes on the channel plan. The program answers when it receives.
// - The counter is the sample clock of the SDR. The program tells several times per second how it relates to the
//   clock of this computer (CLOCK_MONOTONIC for both). So lgw_get_trigcnt never waits for the program.
// - If the program stops or the radio stops, the station ends. As a daemon, or in a slave process, it is started again.
//
// The other side is station_bridge.py in gr-lora_sdr. Keep the messages the same in both.

#if defined(CFG_lgwsdr)
#if !defined(CFG_lgw1) || defined(CFG_lgwsim)
#error CFG_lgwsdr needs CFG_lgw1 and excludes CFG_lgwsim
#endif

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#include "s2conf.h"
#include "rt.h"
#include "s2e.h"
#include "lgw/loragw_reg.h"
#include "lgw/loragw_hal.h"

#define PROTOCOL_VERSION   1
#define START_TIMEOUT  15000     // ms, the SDR may need a calibration
#define CLOCK_TIMEOUT  5000000   // us without news from the radio
#define RX_NPKTS       32        // frames that wait for lgw_receive

enum {
    MSG_START = 1,    // to the program
    MSG_SEND,
    MSG_STARTED = 17, // from the program
    MSG_CLOCK,
    MSG_FRAME,
    MSG_NOT_SENT,
};

// One message per packet, in the byte order of the computer. All fields are aligned without padding.
struct msg_start {
    u4_t type;
    u4_t version;
    u4_t sync_word;
    u4_t nchans;
    struct channel {
        u4_t freq;
        u4_t bw;        // Hz
        u4_t sfs;       // bit n: receive SFn
    } chans[LGW_IF_CHAIN_NB];
};

struct msg_send {
    u4_t type;
    u4_t id;            // for MSG_NOT_SENT
    u4_t count_us;      // start of the preamble
    u4_t freq;
    u4_t bw;
    float power;        // dBm
    u2_t preamble;
    u2_t size;
    u1_t sf;
    u1_t cr;            // 1..4: 4/5..4/8
    u1_t invert;
    u1_t crc;
    u1_t payload[256];
};

struct msg_started {
    u4_t type;
    u4_t ok;
    char text[120];     // the reason if not ok
};

struct msg_clock {
    u4_t type;
    s4_t drift_ppb;     // how much faster the counter is than the clock of the computer
    sL_t host_ns;       // CLOCK_MONOTONIC ...
    sL_t counter_ns;    // ... and the counter at the same time
};

struct msg_frame {
    u4_t type;
    u4_t count_us;      // end of the last symbol
    u4_t freq;
    u4_t bw;
    float rssi;
    float snr;
    u2_t size;
    u1_t chan;          // position in msg_start
    u1_t sf;
    u1_t cr;
    u1_t status;        // STAT_CRC_OK, ..
    u2_t unused;
    u1_t payload[256];
};

struct msg_not_sent {
    u4_t type;
    u4_t id;
    char text[56];
};

union msg {
    u4_t type;
    struct msg_started  started;
    struct msg_clock    clock;
    struct msg_frame    frame;
    struct msg_not_sent not_sent;
};

_Static_assert(sizeof(struct msg_start) == 136 && sizeof(struct msg_send) == 288 && sizeof(struct msg_started) == 128 &&
               sizeof(struct msg_clock) == 24 && sizeof(struct msg_frame) == 288 && sizeof(struct msg_not_sent) == 64,
               "The program expects these sizes");

// Variables of the patched libloragw. Beacons and LBT don't exist here.
const uint8_t ifmod_config[LGW_IF_CHAIN_NB] = LGW_IFMODEM_CONFIG;
uint8_t lgwx_device_mode = 0;
uint8_t lgwx_beacon_len = 0;
uint8_t lgwx_beacon_sf = 0;
uint8_t lgwx_lbt_mode = 0;

static int              sock = -1;
static u4_t             sync_word = 0x34;
static u4_t             rf_freqs[LGW_RF_CHAIN_NB];
static struct channel   chans[LGW_IF_CHAIN_NB];    // freq==0: not used
static u1_t             chan2if[LGW_IF_CHAIN_NB];  // msg_start.chans index to IF chain
static struct msg_clock clk;
static struct lgw_pkt_rx_s rx_pkts[RX_NPKTS];
static u4_t             rx_ridx, rx_widx;          // counting on, modulo RX_NPKTS is the place
static u4_t             tx_id;
static sL_t             txbeg, txend;              // counter
static u1_t             pps_latch;


static sL_t counter () {
    sL_t ns = rt_getTime()*1000 - clk.host_ns;
    return (clk.counter_ns + ns + (sL_t)(ns * 1e-9 * clk.drift_ppb)) / 1000;
}


static int bw2hz (int bw) {
    return bw >= BW_500KHZ && bw <= BW_125KHZ ? 500000 >> (bw-BW_500KHZ) : -1;
}


static void on_frame (const struct msg_frame* m) {
    struct lgw_pkt_rx_s* p = &rx_pkts[rx_widx++ % RX_NPKTS];
    memset(p, 0, sizeof(*p));
    p->freq_hz    = m->freq;
    p->if_chain   = m->chan < LGW_IF_CHAIN_NB ? chan2if[m->chan] : 0;
    p->status     = m->status;
    p->count_us   = m->count_us;
    p->modulation = MOD_LORA;
    p->bandwidth  = m->bw==500000 ? BW_500KHZ : m->bw==250000 ? BW_250KHZ : BW_125KHZ;
    p->datarate   = (1<<m->sf) >> 6;               // DR_LORA_SF7 = 2, ..
    p->coderate   = m->cr;                         // CR_LORA_4_5 = 1, ..
    p->rssi       = m->rssi;
    p->snr = p->snr_min = p->snr_max = m->snr;
    p->size       = min(m->size, sizeof(m->payload));
    memcpy(p->payload, m->payload, p->size);
}


// Handle everything that has arrived. Never waits.
static void read_messages () {
    // If too many frames are waiting, the rest stays in the socket
    while( sock >= 0 && rx_widx - rx_ridx < RX_NPKTS ) {
        union msg m;
        ssize_t n = recv(sock, &m, sizeof(m), MSG_DONTWAIT);
        if( n < 0 && errno == EINTR )
            continue;
        if( n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) )
            break;
        if( n <= 0 )
            rt_fatal("Lost connection to radio '%s': %s", getenv("LORAGW_SPI"), n ? strerror(errno) : "closed");
        if( n == sizeof(m.clock) && m.type == MSG_CLOCK ) {
            clk = m.clock;
        }
        else if( n == sizeof(m.frame) && m.type == MSG_FRAME ) {
            on_frame(&m.frame);
        }
        else if( n == sizeof(m.not_sent) && m.type == MSG_NOT_SENT ) {
            LOG(MOD_RAL|ERROR, "Radio did not send frame: %.*s", (int)sizeof(m.not_sent.text), m.not_sent.text);
            if( m.not_sent.id == tx_id )
                txbeg = txend = 0;                 // the station looks at lgw_status shortly after the start
        }
        else {
            LOG(MOD_RAL|ERROR, "Unknown message from radio: type=%d size=%d", m.type, (int)n);
        }
    }
}


int lgw_receive (uint8_t max_pkt, struct lgw_pkt_rx_s *pkt_data) {
    int npkts = 0;
    read_messages();
    while( npkts < max_pkt && rx_ridx != rx_widx )
        pkt_data[npkts++] = rx_pkts[rx_ridx++ % RX_NPKTS];
    return npkts;
}


int lgw_send (struct lgw_pkt_tx_s p) {
    read_messages();
    if( sock < 0 || p.modulation != MOD_LORA || p.no_header || p.tx_mode == ON_GPS ) {
        LOG(MOD_RAL|ERROR, "The radio can't send FSK, implicit headers and beacons");
        return LGW_HAL_ERROR;
    }
    // tx_mode is IMMEDIATE when the LNS gives a preamble length, but count_us is right in this case, too.
    int sf = 6 + __builtin_ctz(p.datarate);        // DR_LORA_SF7 = 2, ..
    struct msg_send m = {
        .type     = MSG_SEND,
        .id       = ++tx_id,
        .count_us = p.count_us,
        .freq     = p.freq_hz,
        .bw       = bw2hz(p.bandwidth),
        .power    = p.rf_power,
        .preamble = p.preamble,
        .size     = p.size,
        .sf       = sf,
        .cr       = p.coderate,
        .invert   = p.invert_pol,
        .crc      = !p.no_crc,
    };
    memcpy(m.payload, p.payload, min(p.size, sizeof(m.payload)));
    if( send(sock, &m, sizeof(m), MSG_DONTWAIT|MSG_NOSIGNAL) != sizeof(m) ) {
        LOG(MOD_RAL|ERROR, "Failed to pass frame to radio: %s", strerror(errno));
        return LGW_HAL_ERROR;
    }
    sL_t t = counter();
    int bw = p.bandwidth==BW_500KHZ ? BW500 : p.bandwidth==BW_250KHZ ? BW250 : BW125;
    txbeg = t + (s4_t)(p.count_us - (u4_t)t);
    txend = txbeg + s2e_calcDnAirTime(rps_make(SF12+12-sf, bw), p.size, !p.no_crc, p.preamble);
    return LGW_HAL_SUCCESS;
}


int lgw_status (uint8_t select, uint8_t *code) {
    read_messages();
    sL_t t = counter();
    *code = t < txbeg ? TX_SCHEDULED : t < txend ? TX_EMITTING : TX_FREE;
    return LGW_HAL_SUCCESS;
}


int lgw_abort_tx (void) {
    // What the radio has got is sent. The station only calls this if it didn't send.
    txbeg = txend = 0;
    return LGW_HAL_SUCCESS;
}


int lgw_get_trigcnt (uint32_t* trig_cnt_us) {
    read_messages();
    sL_t age = rt_getTime() - clk.host_ns/1000;
    if( sock >= 0 && age > CLOCK_TIMEOUT && rx_widx - rx_ridx < RX_NPKTS )
        rt_fatal("No time from radio '%s' since %~T", getenv("LORAGW_SPI"), age);
    // There is no PPS input. The station takes 0 as no pulse.
    trig_cnt_us[0] = pps_latch ? 0 : counter();
    return LGW_HAL_SUCCESS;
}


int lgw_stop (void) {
    if( sock >= 0 )
        close(sock);
    sock = -1;
    rx_ridx = rx_widx = 0;
    txbeg = txend = 0;
    memset(chans, 0, sizeof(chans));
    memset(rf_freqs, 0, sizeof(rf_freqs));
    return LGW_HAL_SUCCESS;
}


// Wait for a message. Returns 0 if none came in time.
static int wait_message (union msg* m, ustime_t deadline) {
    while(1) {
        struct pollfd p = { .fd = sock, .events = POLLIN };
        int ms = (deadline - rt_getTime()) / 1000;
        int n = ms > 0 ? poll(&p, 1, ms) : 0;
        if( n > 0 ) {
            memset(m, 0, sizeof(*m));
            n = recv(sock, m, sizeof(*m), 0);
            if( n == 0 ) {
                errno = ECONNRESET;
                n = -1;
            }
        }
        if( n == 0 )
            errno = ETIMEDOUT;
        if( n >= 0 || errno != EINTR )
            return n > 0;
    }
}


int lgw_start () {
    const char* path = getenv("LORAGW_SPI");
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    struct msg_start start = { .type = MSG_START, .version = PROTOCOL_VERSION, .sync_word = sync_word };
    ustime_t deadline = rt_millis_ahead(START_TIMEOUT);
    union msg m;

    if( sock >= 0 )
        return LGW_HAL_ERROR;
    for( int i=0; i<LGW_IF_CHAIN_NB; i++ ) {
        if( chans[i].freq ) {
            chan2if[start.nchans] = i;
            start.chans[start.nchans++] = chans[i];
        }
    }
    if( path == NULL || strlen(path) >= sizeof(addr.sun_path) ) {
        LOG(MOD_RAL|ERROR, "Illegal path of the radio: %s", path);
        return LGW_HAL_ERROR;
    }
    strcpy(addr.sun_path, path);
    if( (sock = socket(AF_UNIX, SOCK_SEQPACKET|SOCK_CLOEXEC, 0)) < 0 ||
        connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0 ||
        send(sock, &start, sizeof(start), MSG_NOSIGNAL) != sizeof(start) ||
        !wait_message(&m, deadline) ) {
        LOG(MOD_RAL|ERROR, "Failed to start radio '%s': %s", path, strerror(errno));
        goto fail;
    }
    if( m.type != MSG_STARTED || !m.started.ok ) {
        LOG(MOD_RAL|ERROR, "Radio '%s' refuses to start: %.*s", path, (int)sizeof(m.started.text), m.started.text);
        goto fail;
    }
    // The first message after this is the clock
    if( !wait_message(&m, deadline) || m.type != MSG_CLOCK ) {
        LOG(MOD_RAL|ERROR, "No time from radio '%s'", path);
        goto fail;
    }
    clk = m.clock;
    LOG(MOD_RAL|INFO, "Radio '%s' receives %d channels, counter=0x%lX", path, start.nchans, counter());
    return LGW_HAL_SUCCESS;

 fail:
    lgw_stop();
    return LGW_HAL_ERROR;
}


int lgw_reg_w (uint16_t register_id, int32_t reg_value) {
    if( register_id == LGW_GPS_EN )
        pps_latch = reg_value;
    return LGW_REG_SUCCESS;
}


int lgw_board_setconf (struct lgw_conf_board_s conf) {
    sync_word = conf.lorawan_public ? 0x34 : 0x12;
    return LGW_HAL_SUCCESS;
}


int lgw_rxrf_setconf (uint8_t rf_chain, struct lgw_conf_rxrf_s conf) {
    if( rf_chain >= LGW_RF_CHAIN_NB )
        return LGW_HAL_ERROR;
    // Only to get the frequencies of the channels. The radio chooses its own.
    rf_freqs[rf_chain] = conf.enable ? conf.freq_hz : 0;
    return LGW_HAL_SUCCESS;
}


int lgw_rxif_setconf (uint8_t if_chain, struct lgw_conf_rxif_s conf) {
    if( if_chain >= LGW_IF_CHAIN_NB )
        return LGW_HAL_ERROR;
    chans[if_chain].freq = 0;
    if( !conf.enable )
        return LGW_HAL_SUCCESS;
    if( if_chain == LGW_IF_CHAIN_NB-1 ) {
        LOG(MOD_RAL|WARNING, "The radio can't receive FSK - channel ignored");
        return LGW_HAL_SUCCESS;
    }
    int bw = conf.bandwidth ? bw2hz(conf.bandwidth) : if_chain < LGW_MULTI_NB ? 125000 : 250000;
    u4_t sfs = conf.datarate ? conf.datarate : if_chain < LGW_MULTI_NB ? DR_LORA_MULTI : DR_LORA_SF9;
    if( conf.rf_chain >= LGW_RF_CHAIN_NB || !rf_freqs[conf.rf_chain] || bw < 0 || (sfs & ~DR_LORA_MULTI) ) {
        LOG(MOD_RAL|ERROR, "Illegal settings of IF chain %d", if_chain);
        return LGW_HAL_ERROR;
    }
    chans[if_chain] = (struct channel) {
        .freq = rf_freqs[conf.rf_chain] + conf.freq_hz,
        .bw   = bw,
        .sfs  = sfs << 6,                          // DR_LORA_SF7 = 2, ..
    };
    return LGW_HAL_SUCCESS;
}


int lgw_txgain_setconf (struct lgw_tx_gain_lut_s* conf) {
    return LGW_HAL_SUCCESS;                        // for the hardware of an SX1301
}


int lgw_lbt_setconf (struct lgw_conf_lbt_s conf) {
    if( !conf.enable )
        return LGW_HAL_SUCCESS;
    LOG(MOD_RAL|ERROR, "The radio can't listen before it talks");
    return LGW_HAL_ERROR;
}


str_t lgw_version_info () {
    return "SDR";
}

#endif // CFG_lgwsdr
