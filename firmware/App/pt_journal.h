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

#if PT_RUNTIME == 5
typedef enum { PT_JOURNAL_SCAN, PT_JOURNAL_ERASE, PT_JOURNAL_PROGRAM, PT_JOURNAL_VERIFY } PtJournalStage;
typedef struct {
    uint64_t words[PT_RECORD_BYTES / sizeof(uint64_t)];
    uint32_t id;
    uint16_t offset;
    uint8_t page;
    uint8_t index;
    PtJournalStage stage;
} PtJournalWrite;

bool pt_journal_prepare(const PtJournal *journal, const PtAttempt *attempt, PtJournalWrite *write);
bool pt_journal_find_slot(const PtJournal *journal, const PtFlash *flash, PtJournalWrite *write);
bool pt_journal_commit(PtJournal *journal, const PtFlash *flash, const PtJournalWrite *write);
#endif

#endif
