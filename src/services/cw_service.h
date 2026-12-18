#pragma once

#include "driver/board_pins.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum CwSource : uint8_t { CW_SOURCE_MIC = 0, CW_SOURCE_NRL = 1 };
enum CwElement : uint8_t { CW_ELEMENT_DIT = 0, CW_ELEMENT_DAH = 1 };
// Practice modes: TX shows a letter to key back; RX plays a letter (from the
// Koch-unlocked set) that must be copied and keyed back as the answer.
enum CwPracticeMode : uint8_t { CW_PRACTICE_OFF = 0, CW_PRACTICE_TX = 1, CW_PRACTICE_RX = 2 };
// Practice character sets: KOCH follows the persistent unlock progression;
// LETTERS/DIGITS/CUSTOM make their whole set available immediately. CUSTOM is
// edited over AT (AT+CWSET=CUSTOM:...).
enum CwCharset : uint8_t { CW_CHARSET_KOCH = 0, CW_CHARSET_LETTERS = 1,
                           CW_CHARSET_DIGITS = 2, CW_CHARSET_CUSTOM = 3 };

struct CwLetterStat {
    char letter;
    uint16_t attempts;
    uint16_t correct;
};

struct CwSnapshot {
    char rx_text[49];
    char rx_letters[97];
    char rx_code[97];
    char tx_text[33];
    char tx_letters[97];
    char tx_code[97];
    char current_pattern[8];
    char practice_target;       // TX: shown letter. RX: hidden answer -- never display it.
    uint16_t wpm;
    uint8_t accuracy_percent;
    uint8_t timing_percent;   // key-timing quality (dit:dah ratio), practice mode
    uint8_t practice_mode;    // CwPracticeMode
    uint8_t koch_unlocked;    // letters available in practice (2..36)
    uint8_t charset;          // CwCharset
    bool adaptive_wpm;        // practice speed follows answer accuracy
    bool copy_awaiting;       // RX: target played, waiting for the keyed answer
    char copy_revealed;       // RX: previous target revealed as feedback ('\0' = none)
    bool copy_last_correct;   // RX: previous answer result
    uint16_t practice_attempts;
    uint32_t revision;
    bool practice_enabled;
    bool sending;
};

#if defined(NRL_HAS_SIGNALING) && NRL_HAS_SIGNALING

void CW_SERVICE_Init(void);
void CW_SERVICE_RecordReceived(CwSource source, char character,
                               const char *pattern, uint16_t wpm);
void CW_SERVICE_InputElement(CwElement element);
// Straight-key input for touch UIs: KeyDown starts the sidetone immediately,
// KeyUp stops it and classifies the held duration into a dit/dah element
// (threshold follows the current WPM). Durations feed the practice-mode
// timing score. KeyUp without a preceding KeyDown is ignored.
void CW_SERVICE_KeyDown(void);
void CW_SERVICE_KeyUp(void);
// Single-paddle keyer for touch UIs: while held, the service emits a stream
// of the given element with standard 1:3:1 WPM timing and sidetone, like an
// electronic keyer. Starting with the other element mid-stream switches it
// (finger slide); PaddleStop finishes the current element plus space, then
// stops. Keyer elements score as ideal timing in practice mode.
void CW_SERVICE_PaddleStart(CwElement element);
void CW_SERVICE_PaddleStop(void);
void CW_SERVICE_FinishCharacter(void);
void CW_SERVICE_Delete(void);
bool CW_SERVICE_Send(void);
void CW_SERVICE_Clear(void);
void CW_SERVICE_SetPractice(bool enabled);   // legacy toggle: maps to TX / OFF
void CW_SERVICE_SetPracticeMode(CwPracticeMode mode);
// RX practice: play the current hidden target again (no-op outside RX).
void CW_SERVICE_ReplayTarget(void);
// Practice character set. CUSTOM copies and validates `custom` (A-Z/0-9 only,
// deduplicated); nullptr keeps the previously stored custom set. Persists.
void CW_SERVICE_SetCharset(CwCharset charset, const char *custom);
void CW_SERVICE_SetAdaptiveWpm(bool enabled);
// Per-letter practice stats in Koch order; returns entries written (<=36).
size_t CW_SERVICE_GetLetterStats(CwLetterStat *out, size_t capacity);
// The active custom set (empty string when unset).
void CW_SERVICE_GetCustomCharset(char *out, size_t capacity);
void CW_SERVICE_GetSnapshot(CwSnapshot *out);
void CW_SERVICE_PollPersist(void);

#else

// Boards with NRL_HAS_SIGNALING 0 build without the CW keyer/practice stack;
// every entry point compiles to a no-op so callers need no board guards.
inline void CW_SERVICE_Init(void) {}
inline void CW_SERVICE_RecordReceived(CwSource, char, const char *, uint16_t) {}
inline void CW_SERVICE_InputElement(CwElement) {}
inline void CW_SERVICE_KeyDown(void) {}
inline void CW_SERVICE_KeyUp(void) {}
inline void CW_SERVICE_PaddleStart(CwElement) {}
inline void CW_SERVICE_PaddleStop(void) {}
inline void CW_SERVICE_FinishCharacter(void) {}
inline void CW_SERVICE_Delete(void) {}
inline bool CW_SERVICE_Send(void) { return false; }
inline void CW_SERVICE_Clear(void) {}
inline void CW_SERVICE_SetPractice(bool) {}
inline void CW_SERVICE_SetPracticeMode(CwPracticeMode) {}
inline void CW_SERVICE_ReplayTarget(void) {}
inline void CW_SERVICE_SetCharset(CwCharset, const char *) {}
inline void CW_SERVICE_SetAdaptiveWpm(bool) {}
inline size_t CW_SERVICE_GetLetterStats(CwLetterStat *, size_t) { return 0; }
inline void CW_SERVICE_GetCustomCharset(char *out, size_t capacity)
{
    if (out != nullptr && capacity > 0u) out[0] = '\0';
}
inline void CW_SERVICE_GetSnapshot(CwSnapshot *out)
{
    if (out != nullptr) *out = CwSnapshot{};
}
inline void CW_SERVICE_PollPersist(void) {}

#endif
