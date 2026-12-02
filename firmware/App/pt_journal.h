#ifndef PT_JOURNAL_H
#define PT_JOURNAL_H

#include "pt_round.h"

enum {
    PT_JOURNAL_PAGES = 2,
    PT_JOURNAL_PAGE_BYTES = 2048,
    PT_RECORD_BYTES = 48,
    PT_RECENT_ATTEMPTS = 8,
};

typedef struct {
    void *context;
    bool (*read)(void *context, uint32_t offset, void *output, uint32_t length);
    bool (*program)(void *context, uint32_t offset, uint64_t value);
    bool (*erase_page)(void *context, uint8_t page);
} PtFlash;

typedef struct {
    PtAttempt attempts[PT_RECENT_ATTEMPTS];
    uint8_t page[PT_RECENT_ATTEMPTS];
    uint8_t count;
    uint32_t newest;
} PtJournal;

bool pt_journal_load(PtJournal *journal, const PtFlash *flash);
bool pt_journal_append(PtJournal *journal, const PtFlash *flash, const PtAttempt *attempt);

#endif
