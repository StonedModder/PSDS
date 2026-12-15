/* psds_pad.h — PSDS dual-screen GamePad pairing for third-party PS5 homebrew.
 *
 * A host links this ABI to discover a waiting GamePad, pair it explicitly for
 * one app, remember or forget that pad, then open a stream session
 * (frame / input / audio / close). It does not depend on the ps5-3ds app.
 *
 * Ownership
 * - PsdsPadRegistry: created by psds_pad_registry_open; freed by
 *   psds_pad_registry_close. Owns the per-app remembered token store.
 * - PsdsPadPairing: created by psds_pad_pairing_begin; consumed by
 *   psds_pad_pairing_confirm or cancelled by psds_pad_pairing_cancel.
 * - PsdsPadSession: created by psds_pad_open; freed by psds_pad_close.
 *   At most one open session per pad. Close releases controls and stops I/O.
 * - Caller-owned: PsdsPadInfo arrays, pixel/audio buffers, PsdsPadInput,
 *   code/token output buffers. The library never frees them.
 * - NULL out pointers and already-closed handles are invalid unless noted.
 *
 * Pairing rules
 * - Explicit, per-app opt-in: each app_id has its own registry; tokens from
 *   one app never authorize another.
 * - no shared global secret across apps or devices.
 * - No trust-on-first-use without a code shown on the console and typed by the
 *   user before a token is issued. Wrong or expired codes deny.
 *
 * Limits are the PSDS_PAD_*_MAX / LEN macros below. Exceeding them returns
 * PSDS_PAD_ERR_INVALID. Pixel frames are 854×480; audio is 48 kHz s16 stereo.
 */
#ifndef PSDS_PAD_H
#define PSDS_PAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSDS_PAD_API_VERSION 1

#define PSDS_PAD_APP_ID_MAX 64
#define PSDS_PAD_ID_MAX 64
#define PSDS_PAD_TOKEN_BYTES 32
#define PSDS_PAD_TOKEN_MAX 65 /* hex of TOKEN_BYTES + NUL */
#define PSDS_PAD_CODE_LEN 6
#define PSDS_PAD_NAME_MAX 24
#define PSDS_PAD_MAX_DETECTED 8
#define PSDS_PAD_WIDTH 854
#define PSDS_PAD_HEIGHT 480
#define PSDS_PAD_AUDIO_HZ 48000
#define PSDS_PAD_PAIRING_TIMEOUT_MS 120000
#define PSDS_PAD_DETECT_TIMEOUT_MS 3000

typedef enum PsdsPadStatus {
    PSDS_PAD_OK = 0,
    PSDS_PAD_ERR_INVALID = 1,       /* bad args, oversized id, bad format */
    PSDS_PAD_ERR_NOT_FOUND = 2,     /* pad or remembered entry missing */
    PSDS_PAD_ERR_BUSY = 3,          /* pad already owned / session open */
    PSDS_PAD_ERR_DENIED = 4,        /* unpaired, wrong code, wrong token */
    PSDS_PAD_ERR_EXPIRED = 5,       /* pairing challenge timed out */
    PSDS_PAD_ERR_INCOMPATIBLE = 6,  /* unsupported Stream / protocol version */
    PSDS_PAD_ERR_IO = 7,            /* transport or encode failure */
    PSDS_PAD_ERR_CLOSED = 8,        /* session ended or pad gone */
    PSDS_PAD_ERR_NO_MEMORY = 9,
    PSDS_PAD_ERR_ALREADY = 10,      /* already paired / remembered */
    PSDS_PAD_ERR_CANCELLED = 11
} PsdsPadStatus;

typedef enum PsdsPadPixelFormat {
    PSDS_PAD_RGBA = 0,
    PSDS_PAD_BGRA = 1
} PsdsPadPixelFormat;

/* Button bits match the Stream report layout used by libwupstream. */
enum {
    PSDS_PAD_BTN_A = 0x8000,
    PSDS_PAD_BTN_B = 0x4000,
    PSDS_PAD_BTN_X = 0x2000,
    PSDS_PAD_BTN_Y = 0x1000,
    PSDS_PAD_BTN_LEFT = 0x0800,
    PSDS_PAD_BTN_RIGHT = 0x0400,
    PSDS_PAD_BTN_UP = 0x0200,
    PSDS_PAD_BTN_DOWN = 0x0100,
    PSDS_PAD_BTN_ZL = 0x0080,
    PSDS_PAD_BTN_ZR = 0x0040,
    PSDS_PAD_BTN_L = 0x0020,
    PSDS_PAD_BTN_R = 0x0010,
    PSDS_PAD_BTN_PLUS = 0x0008,
    PSDS_PAD_BTN_MINUS = 0x0004,
    PSDS_PAD_BTN_HOME = 0x0002,
    PSDS_PAD_BTN_L3 = 0x10000,
    PSDS_PAD_BTN_R3 = 0x20000,
    PSDS_PAD_BTN_TV = 0x40000
};

typedef struct PsdsPadInfo {
    char pad_id[PSDS_PAD_ID_MAX];
    char name[PSDS_PAD_NAME_MAX];
    uint32_t version; /* Stream announcement version; 3 expected */
    int waiting;      /* 1 if advertising Ready to Connect */
    int paired;       /* 1 if this registry remembers a token for pad_id */
} PsdsPadInfo;

typedef struct PsdsPadInput {
    uint32_t buttons;
    int lx, ly, rx, ry;           /* 0 at rest; right/up positive */
    int touched, tx, ty;          /* tx 0..853, ty 0..479 when touched */
    int accel[3], gyro[3];
    int volume;                   /* 0..255 */
    int backlight;                /* 1..6, or 0 off */
    int battery;                  /* 0..100, or -1 unknown */
    int charging, plugged;
} PsdsPadInput;

typedef struct PsdsPadRegistry PsdsPadRegistry;
typedef struct PsdsPadPairing PsdsPadPairing;
typedef struct PsdsPadSession PsdsPadSession;

/* Registry: one app_id. path NULL = in-memory only; else JSON file owned by caller path. */
PsdsPadStatus psds_pad_registry_open(const char *app_id, const char *path,
                                     PsdsPadRegistry **out);
void psds_pad_registry_close(PsdsPadRegistry *reg);

/* Opt-in discovery into a caller-owned array. *count is capacity in, filled out. */
PsdsPadStatus psds_pad_detect(PsdsPadRegistry *reg, PsdsPadInfo *out, size_t *count,
                              int timeout_ms);

/* Begin pairing for pad_id. out_code is the console-shown digits the user must type. */
PsdsPadStatus psds_pad_pairing_begin(PsdsPadRegistry *reg, const char *pad_id,
                                     int timeout_ms, PsdsPadPairing **out,
                                     char out_code[PSDS_PAD_CODE_LEN + 1]);
/* Confirm with the typed code; writes a hex token (NUL-terminated) on success. */
PsdsPadStatus psds_pad_pairing_confirm(PsdsPadPairing *pairing, const char *code,
                                       char out_token[PSDS_PAD_TOKEN_MAX]);
void psds_pad_pairing_cancel(PsdsPadPairing *pairing);

PsdsPadStatus psds_pad_remember(PsdsPadRegistry *reg, const char *pad_id,
                                const char *token);
PsdsPadStatus psds_pad_forget(PsdsPadRegistry *reg, const char *pad_id);

/* Open requires a valid token for this app (argument or remembered). */
PsdsPadStatus psds_pad_open(PsdsPadRegistry *reg, const char *pad_id,
                            const char *token, int timeout_ms,
                            PsdsPadSession **out);
/* pixels: PSDS_PAD_WIDTH * PSDS_PAD_HEIGHT * 4 bytes; stride in bytes per row. */
PsdsPadStatus psds_pad_frame(PsdsPadSession *session, const void *pixels, int stride,
                             PsdsPadPixelFormat format);
/* lr: interleaved s16 left/right pairs at PSDS_PAD_AUDIO_HZ. */
PsdsPadStatus psds_pad_audio(PsdsPadSession *session, const int16_t *lr, int frames);
PsdsPadStatus psds_pad_input(PsdsPadSession *session, PsdsPadInput *out);
void psds_pad_close(PsdsPadSession *session);

const char *psds_pad_status_str(PsdsPadStatus status);

#ifdef __cplusplus
}
#endif

#endif /* PSDS_PAD_H */
