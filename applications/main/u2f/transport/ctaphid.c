/*
 * Full CTAPHID transport layer (CTAP1 MSG + CTAP2 CBOR, KEEPALIVE, CANCEL).
 */

#include "ctaphid.h"

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_random.h>
#include <furi_hal_usb_hid_u2f.h>
#include <string.h>

#define TAG        "Ctaphid"
#define WORKER_TAG TAG "Worker"

#define CTAPHID_MAX_PAYLOAD_LEN ((HID_U2F_PACKET_LEN - 7) + 128 * (HID_U2F_PACKET_LEN - 5))

#define CTAPHID_TYPE_MASK 0x80
#define CTAPHID_TYPE_INIT 0x80
#define CTAPHID_TYPE_CONT 0x00

#define CTAPHID_PING      (CTAPHID_TYPE_INIT | 0x01)
#define CTAPHID_MSG       (CTAPHID_TYPE_INIT | 0x03)
#define CTAPHID_LOCK      (CTAPHID_TYPE_INIT | 0x04)
#define CTAPHID_INIT      (CTAPHID_TYPE_INIT | 0x06)
#define CTAPHID_WINK      (CTAPHID_TYPE_INIT | 0x08)
#define CTAPHID_CBOR      (CTAPHID_TYPE_INIT | 0x10)
#define CTAPHID_CANCEL    (CTAPHID_TYPE_INIT | 0x11)
#define CTAPHID_KEEPALIVE (CTAPHID_TYPE_INIT | 0x3B)
#define CTAPHID_ERROR     (CTAPHID_TYPE_INIT | 0x3F)

#define CTAPHID_ERR_NONE          0x00
#define CTAPHID_ERR_INVALID_CMD   0x01
#define CTAPHID_ERR_INVALID_PAR   0x02
#define CTAPHID_ERR_INVALID_LEN   0x03
#define CTAPHID_ERR_INVALID_SEQ   0x04
#define CTAPHID_ERR_MSG_TIMEOUT   0x05
#define CTAPHID_ERR_CHANNEL_BUSY  0x06
#define CTAPHID_ERR_LOCK_REQUIRED 0x0A
#define CTAPHID_ERR_INVALID_CID   0x0B
#define CTAPHID_ERR_OTHER         0x7F

#define CTAPHID_CAPABILITY_WINK 0x01
#define CTAPHID_CAPABILITY_CBOR 0x04
/* CAPABILITY_NMSG (0x08) is 0 because U2F MSG is supported */

#define CTAPHID_BROADCAST_CID 0xFFFFFFFFUL

typedef enum {
    WorkerEvtReserved = (1 << 0),
    WorkerEvtStop = (1 << 1),
    WorkerEvtConnect = (1 << 2),
    WorkerEvtDisconnect = (1 << 3),
    WorkerEvtRequest = (1 << 4),
    WorkerEvtUnlock = (1 << 5),
} WorkerEvtFlags;

struct CtaphidPacket {
    uint32_t cid;
    uint16_t len;
    uint8_t cmd;
    uint8_t payload[CTAPHID_MAX_PAYLOAD_LEN];
};

struct Ctaphid {
    FuriThread* thread;
    FuriTimer* lock_timer;
    uint8_t seq_id_last;
    uint16_t req_buf_ptr;
    uint32_t req_len_left;
    uint32_t lock_cid;
    bool lock;
    uint32_t next_cid;
    uint32_t active_cbor_cid;
    bool cbor_in_progress;
    U2fData* u2f_instance;
    Fido2Engine* fido2_instance;
    struct CtaphidPacket packet;
};

static void ctaphid_event_callback(HidU2fEvent ev, void* context) {
    furi_assert(context);
    Ctaphid* hid = context;
    if(ev == HidU2fDisconnected) {
        furi_thread_flags_set(furi_thread_get_id(hid->thread), WorkerEvtDisconnect);
    } else if(ev == HidU2fConnected) {
        furi_thread_flags_set(furi_thread_get_id(hid->thread), WorkerEvtConnect);
    } else if(ev == HidU2fRequest) {
        furi_thread_flags_set(furi_thread_get_id(hid->thread), WorkerEvtRequest);
    }
}

static void ctaphid_lock_timeout_callback(void* context) {
    furi_assert(context);
    Ctaphid* hid = context;
    furi_thread_flags_set(furi_thread_get_id(hid->thread), WorkerEvtUnlock);
}

static void
    ctaphid_send_frame_response(uint32_t cid, uint8_t cmd, const uint8_t* payload, uint16_t len) {
    uint8_t packet_buf[HID_U2F_PACKET_LEN];
    uint16_t len_remain = len;
    uint8_t len_cur = 0;
    uint8_t seq_cnt = 0;
    uint16_t data_ptr = 0;

    memset(packet_buf, 0, HID_U2F_PACKET_LEN);
    memcpy(packet_buf, &cid, sizeof(uint32_t));
    packet_buf[4] = cmd;
    packet_buf[5] = len >> 8;
    packet_buf[6] = len & 0xFF;

    len_cur = (len_remain < (HID_U2F_PACKET_LEN - 7)) ? len_remain : (HID_U2F_PACKET_LEN - 7);
    if(len_cur > 0 && payload) {
        memcpy(&packet_buf[7], payload, len_cur);
    }
    furi_hal_hid_u2f_send_response(packet_buf, HID_U2F_PACKET_LEN);
    data_ptr = len_cur;
    len_remain -= len_cur;

    while(len_remain > 0) {
        memset(&packet_buf[4], 0, HID_U2F_PACKET_LEN - 4);
        packet_buf[4] = seq_cnt;
        len_cur = (len_remain < (HID_U2F_PACKET_LEN - 5)) ? len_remain : (HID_U2F_PACKET_LEN - 5);
        memcpy(&packet_buf[5], &payload[data_ptr], len_cur);
        furi_hal_hid_u2f_send_response(packet_buf, HID_U2F_PACKET_LEN);
        seq_cnt++;
        len_remain -= len_cur;
        data_ptr += len_cur;
    }
}

static void ctaphid_send_response(Ctaphid* hid) {
    ctaphid_send_frame_response(
        hid->packet.cid, hid->packet.cmd, hid->packet.payload, hid->packet.len);
}

static void ctaphid_send_error(uint32_t cid, uint8_t error) {
    ctaphid_send_frame_response(cid, CTAPHID_ERROR, &error, 1);
}

bool ctaphid_poll_cancel_and_keepalive(Ctaphid* hid, CtaphidKeepaliveStatus status) {
    if(!hid || !hid->cbor_in_progress) return false;

    uint8_t ka = (uint8_t)status;
    ctaphid_send_frame_response(hid->active_cbor_cid, CTAPHID_KEEPALIVE, &ka, 1);

    uint32_t flags = furi_thread_flags_get();
    if(flags & WorkerEvtStop) return true;
    if(flags & WorkerEvtDisconnect) return true;
    if(flags & WorkerEvtRequest) {
        furi_thread_flags_clear(WorkerEvtRequest);
        uint8_t pkt[HID_U2F_PACKET_LEN];
        uint32_t len = furi_hal_hid_u2f_get_request(pkt);
        if(len >= 7) {
            uint32_t cid = 0;
            memcpy(&cid, pkt, 4);
            if(cid == hid->active_cbor_cid && pkt[4] == CTAPHID_CANCEL) {
                return true;
            } else if(cid != hid->active_cbor_cid) {
                ctaphid_send_error(cid, CTAPHID_ERR_CHANNEL_BUSY);
            }
        }
    }
    return false;
}

static uint32_t ctaphid_alloc_cid(Ctaphid* hid) {
    uint32_t cid = furi_hal_random_get();
    if(cid == 0 || cid == CTAPHID_BROADCAST_CID) {
        cid = ++hid->next_cid;
        if(cid == 0 || cid == CTAPHID_BROADCAST_CID) cid = 1;
    }
    return cid;
}

static bool ctaphid_parse_request(Ctaphid* hid) {
    FURI_LOG_D(
        WORKER_TAG, "Req cid=%lX cmd=%x len=%u", hid->packet.cid, hid->packet.cmd, hid->packet.len);

    if(hid->packet.cmd == CTAPHID_PING) {
        if(hid->packet.cid == 0 || hid->packet.cid == CTAPHID_BROADCAST_CID) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CID);
            return true;
        }
        ctaphid_send_response(hid);
        return true;

    } else if(hid->packet.cmd == CTAPHID_MSG) {
        if(hid->packet.cid == 0 || hid->packet.cid == CTAPHID_BROADCAST_CID) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CID);
            return true;
        }
        if(hid->lock && hid->packet.cid != hid->lock_cid) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_CHANNEL_BUSY);
            return true;
        }
        uint16_t resp_len = u2f_msg_parse(hid->u2f_instance, hid->packet.payload, hid->packet.len);
        if(resp_len > 0) {
            hid->packet.len = resp_len;
            ctaphid_send_response(hid);
        } else {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CMD);
        }
        return true;

    } else if(hid->packet.cmd == CTAPHID_CBOR) {
        if(hid->packet.cid == 0 || hid->packet.cid == CTAPHID_BROADCAST_CID) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CID);
            return true;
        }
        if(hid->lock && hid->packet.cid != hid->lock_cid) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_CHANNEL_BUSY);
            return true;
        }
        if(hid->packet.len == 0) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_LEN);
            return true;
        }
        if(!hid->fido2_instance) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CMD);
            return true;
        }

        uint8_t* resp_buf = malloc(FIDO2_MAX_MSG_SIZE + 64U);
        if(!resp_buf) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_OTHER);
            return true;
        }
        hid->cbor_in_progress = true;
        hid->active_cbor_cid = hid->packet.cid;
        size_t resp_len = fido2_engine_handle_cbor(
            hid->fido2_instance,
            hid->packet.payload,
            hid->packet.len,
            resp_buf,
            FIDO2_MAX_MSG_SIZE + 64U);
        hid->cbor_in_progress = false;
        hid->active_cbor_cid = 0;

        if(resp_len > 0 && resp_len <= CTAPHID_MAX_PAYLOAD_LEN) {
            ctaphid_send_frame_response(
                hid->packet.cid, CTAPHID_CBOR, resp_buf, (uint16_t)resp_len);
        } else {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_OTHER);
        }
        free(resp_buf);
        return true;

    } else if(hid->packet.cmd == CTAPHID_CANCEL) {
        /* Spurious CANCEL when no CBOR request is active is ignored per spec */
        return true;

    } else if(hid->packet.cmd == CTAPHID_LOCK) {
        if(hid->packet.cid == 0 || hid->packet.cid == CTAPHID_BROADCAST_CID) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CID);
            return true;
        }
        if(hid->lock && hid->packet.cid != hid->lock_cid) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_CHANNEL_BUSY);
            return true;
        }
        if(hid->packet.len != 1) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_LEN);
            return true;
        }
        uint8_t lock_timeout = hid->packet.payload[0];
        if(lock_timeout > 10) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_PAR);
            return true;
        }
        if(lock_timeout == 0) {
            furi_timer_stop(hid->lock_timer);
            hid->lock = false;
            hid->lock_cid = 0;
        } else {
            hid->lock = true;
            hid->lock_cid = hid->packet.cid;
            furi_timer_start(hid->lock_timer, lock_timeout * 1000);
        }
        hid->packet.len = 0;
        ctaphid_send_response(hid);
        return true;

    } else if(hid->packet.cmd == CTAPHID_INIT) {
        if(hid->packet.len != 8) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_LEN);
            return true;
        }
        if(hid->lock && hid->packet.cid != hid->lock_cid) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_CHANNEL_BUSY);
            return true;
        }
        uint32_t assigned_cid =
            (hid->packet.cid == CTAPHID_BROADCAST_CID) ? ctaphid_alloc_cid(hid) : hid->packet.cid;
        hid->packet.len = 17;
        memcpy(&(hid->packet.payload[8]), &assigned_cid, sizeof(uint32_t));
        hid->packet.payload[12] = 2; /* CTAPHID protocol version */
        hid->packet.payload[13] = 1; /* Major */
        hid->packet.payload[14] = 0; /* Minor */
        hid->packet.payload[15] = 1; /* Build */
        hid->packet.payload[16] = CTAPHID_CAPABILITY_WINK | CTAPHID_CAPABILITY_CBOR;
        ctaphid_send_response(hid);
        return true;

    } else if(hid->packet.cmd == CTAPHID_WINK) {
        if(hid->packet.len != 0) {
            ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_LEN);
            return true;
        }
        u2f_wink(hid->u2f_instance);
        hid->packet.len = 0;
        ctaphid_send_response(hid);
        return true;
    }

    return false;
}

static int32_t ctaphid_worker(void* context) {
    Ctaphid* hid = context;
    uint8_t packet_buf[HID_U2F_PACKET_LEN];

    FURI_LOG_D(WORKER_TAG, "Init");

    FuriHalUsbInterface* usb_mode_prev = furi_hal_usb_get_config();
    furi_check(furi_hal_usb_set_config(&usb_hid_u2f, NULL) == true);

    hid->lock_timer = furi_timer_alloc(ctaphid_lock_timeout_callback, FuriTimerTypeOnce, hid);
    furi_hal_hid_u2f_set_callback(ctaphid_event_callback, hid);

    while(1) {
        uint32_t flags = furi_thread_flags_wait(
            WorkerEvtStop | WorkerEvtConnect | WorkerEvtDisconnect | WorkerEvtRequest |
                WorkerEvtUnlock,
            FuriFlagWaitAny,
            FuriWaitForever);
        furi_check(!(flags & FuriFlagError));
        if(flags & WorkerEvtStop) break;
        if(flags & WorkerEvtConnect) {
            u2f_set_state(hid->u2f_instance, 1);
            if(hid->fido2_instance) fido2_engine_on_usb_connect(hid->fido2_instance);
            FURI_LOG_D(WORKER_TAG, "Connect");
        }
        if(flags & WorkerEvtDisconnect) {
            u2f_set_state(hid->u2f_instance, 0);
            if(hid->fido2_instance) fido2_engine_on_usb_disconnect(hid->fido2_instance);
            FURI_LOG_D(WORKER_TAG, "Disconnect");
        }
        if(flags & WorkerEvtUnlock) {
            hid->lock = false;
            hid->lock_cid = 0;
        }
        if(flags & WorkerEvtRequest) {
            uint32_t len_cur = furi_hal_hid_u2f_get_request(packet_buf);
            do {
                if(len_cur < 5) {
                    hid->req_len_left = 0;
                    break;
                }
                if((packet_buf[4] & CTAPHID_TYPE_MASK) == CTAPHID_TYPE_INIT) {
                    if(len_cur < 7) {
                        hid->req_len_left = 0;
                        break;
                    }
                    uint32_t req_cid = 0;
                    memcpy(&req_cid, packet_buf, 4);
                    uint16_t pkt_len = (packet_buf[5] << 8) | packet_buf[6];
                    if(pkt_len > CTAPHID_MAX_PAYLOAD_LEN) {
                        hid->req_len_left = 0;
                        ctaphid_send_error(req_cid, CTAPHID_ERR_INVALID_LEN);
                        break;
                    }
                    hid->packet.cid = req_cid;
                    hid->packet.cmd = packet_buf[4];
                    hid->packet.len = pkt_len;
                    if(hid->packet.len > (len_cur - 7)) {
                        hid->req_len_left = hid->packet.len - (len_cur - 7);
                        len_cur = len_cur - 7;
                    } else {
                        hid->req_len_left = 0;
                        len_cur = hid->packet.len;
                    }
                    hid->seq_id_last = 0;
                    hid->req_buf_ptr = len_cur;
                    if(len_cur > 0) memcpy(hid->packet.payload, &packet_buf[7], len_cur);
                    memset(
                        hid->packet.payload + len_cur, 0, sizeof(hid->packet.payload) - len_cur);
                } else {
                    if(hid->req_len_left == 0) {
                        break;
                    }
                    uint32_t cid_temp = 0;
                    memcpy(&cid_temp, packet_buf, 4);
                    if(cid_temp != hid->packet.cid) {
                        break;
                    }
                    uint8_t seq_temp = packet_buf[4];
                    if(seq_temp == hid->seq_id_last) {
                        if(hid->req_len_left > (len_cur - 5)) {
                            len_cur = len_cur - 5;
                            hid->req_len_left -= len_cur;
                        } else {
                            len_cur = hid->req_len_left;
                            hid->req_len_left = 0;
                        }
                        memcpy(&(hid->packet.payload[hid->req_buf_ptr]), &packet_buf[5], len_cur);
                        hid->req_buf_ptr += len_cur;
                        hid->seq_id_last++;
                    } else {
                        hid->req_len_left = 0;
                        ctaphid_send_error(cid_temp, CTAPHID_ERR_INVALID_SEQ);
                        break;
                    }
                }
                if(hid->req_len_left == 0) {
                    if(!ctaphid_parse_request(hid)) {
                        ctaphid_send_error(hid->packet.cid, CTAPHID_ERR_INVALID_CMD);
                    }
                    hid->packet.cid = 0;
                    hid->packet.cmd = 0;
                    hid->packet.len = 0;
                    memset(hid->packet.payload, 0, sizeof(hid->packet.payload));
                }
            } while(0);
        }
    }

    furi_timer_stop(hid->lock_timer);
    furi_timer_free(hid->lock_timer);

    furi_hal_hid_u2f_set_callback(NULL, NULL);
    furi_hal_usb_set_config(usb_mode_prev, NULL);
    FURI_LOG_D(WORKER_TAG, "End");
    return 0;
}

Ctaphid* ctaphid_start(U2fData* u2f_inst, Fido2Engine* fido2_inst) {
    Ctaphid* hid = malloc(sizeof(Ctaphid));
    memset(hid, 0, sizeof(Ctaphid));
    hid->u2f_instance = u2f_inst;
    hid->fido2_instance = fido2_inst;
    hid->next_cid = 1;

    hid->thread = furi_thread_alloc_ex("CtaphidWorker", 4096, ctaphid_worker, hid);
    furi_thread_start(hid->thread);
    return hid;
}

void ctaphid_stop(Ctaphid* hid) {
    furi_assert(hid);
    furi_thread_flags_set(furi_thread_get_id(hid->thread), WorkerEvtStop);
    furi_thread_join(hid->thread);
    furi_thread_free(hid->thread);
    free(hid);
}
