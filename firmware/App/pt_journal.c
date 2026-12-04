#include "pt_journal.h"

#include <stddef.h>
#include <string.h>

#define PT_RECORD_MAGIC UINT32_C(0x50545531)
#define PT_RECORD_COMPLETE UINT32_C(0x43524321)

enum { RECORDS_PER_PAGE = PT_JOURNAL_PAGE_BYTES / PT_RECORD_BYTES };

typedef struct {
    uint32_t magic;
    uint32_t reserved;
    PtAttempt attempt;
    uint32_t crc;
    uint32_t complete;
} FlashRecord;

_Static_assert(sizeof(PtAttempt) == 32, "PulseTutor stored attempt changed size");
_Static_assert(sizeof(FlashRecord) == PT_RECORD_BYTES, "PulseTutor record changed size");
_Static_assert(offsetof(FlashRecord, crc) == 40, "Commit must occupy the final doubleword");

static uint32_t crc32(const void *data, size_t length)
{
    const uint8_t *bytes = data;
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (UINT32_C(0xedb88320) & mask);
        }
    }
    return ~crc;
}

static bool valid(const FlashRecord *record)
{
    return record->magic == PT_RECORD_MAGIC
        && record->complete == PT_RECORD_COMPLETE
        && record->attempt.id != 0U
        && crc32(record, offsetof(FlashRecord, crc)) == record->crc;
}

static bool erased(const FlashRecord *record)
{
    const uint8_t *bytes = (const uint8_t *)record;
    for (size_t i = 0; i < sizeof *record; ++i) {
        if (bytes[i] != 0xffU) {
            return false;
        }
    }
    return true;
}

static uint32_t offset_at(uint8_t page, unsigned slot)
{
    return (uint32_t)page * PT_JOURNAL_PAGE_BYTES + slot * PT_RECORD_BYTES;
}

static void remember(PtJournal *journal, const PtAttempt *attempt, uint8_t page)
{
    unsigned index = 0;
    while (index < journal->count && journal->attempts[index].id > attempt->id) {
        ++index;
    }
    if (index == PT_RECENT_ATTEMPTS
        || (index < journal->count && journal->attempts[index].id == attempt->id)) {
        return;
    }
    if (journal->count < PT_RECENT_ATTEMPTS) {
        ++journal->count;
    }
    for (unsigned i = journal->count - 1U; i > index; --i) {
        journal->attempts[i] = journal->attempts[i - 1U];
        journal->page[i] = journal->page[i - 1U];
    }
    journal->attempts[index] = *attempt;
    journal->page[index] = page;
    journal->newest = journal->attempts[0].id;
}

bool pt_journal_load(PtJournal *journal, const PtFlash *flash)
{
    *journal = (PtJournal){0};
    for (uint8_t page = 0; page < PT_JOURNAL_PAGES; ++page) {
        for (unsigned slot = 0; slot < RECORDS_PER_PAGE; ++slot) {
            FlashRecord record;
            if (!flash->read(flash->context, offset_at(page, slot), &record, sizeof record)) {
                return false;
            }
            if (valid(&record)) {
                remember(journal, &record.attempt, page);
            }
        }
    }
    return true;
}

bool pt_journal_append(PtJournal *journal, const PtFlash *flash, const PtAttempt *attempt)
{
    if (attempt->id == 0U || attempt->id <= journal->newest) {
        return false;
    }
    uint8_t page = journal->count ? journal->page[0] : 0;
    unsigned slot;
    FlashRecord record;
    for (slot = 0; slot < RECORDS_PER_PAGE; ++slot) {
        if (!flash->read(flash->context, offset_at(page, slot), &record, sizeof record)) {
            return false;
        }
        if (erased(&record)) {
            break;
        }
    }
    if (slot == RECORDS_PER_PAGE) {
        page ^= 1U;
        for (uint8_t i = 0; i < journal->count; ++i) {
            if (journal->page[i] == page) {
                return false;
            }
        }
        if (!flash->erase_page(flash->context, page)) {
            return false;
        }
        slot = 0;
    }

    record = (FlashRecord){
        .magic = PT_RECORD_MAGIC,
        .attempt = *attempt,
        .complete = PT_RECORD_COMPLETE,
    };
    record.crc = crc32(&record, offsetof(FlashRecord, crc));
    uint32_t offset = offset_at(page, slot);
    const uint8_t *bytes = (const uint8_t *)&record;
    for (unsigned i = 0; i < sizeof record; i += sizeof(uint64_t)) {
        uint64_t doubleword;
        memcpy(&doubleword, bytes + i, sizeof doubleword);
        if (!flash->program(flash->context, offset + i, doubleword)) {
            return false;
        }
    }

    FlashRecord readback;
    if (!flash->read(flash->context, offset, &readback, sizeof readback) || !valid(&readback)
        || readback.attempt.id != attempt->id) {
        return false;
    }
    remember(journal, attempt, page);
    return true;
}

#if PT_RUNTIME == 5
bool pt_journal_prepare(const PtJournal *journal, const PtAttempt *attempt, PtJournalWrite *write)
{
    if (attempt->id == 0U || attempt->id <= journal->newest) {
        return false;
    }
    FlashRecord record = {.magic = PT_RECORD_MAGIC, .attempt = *attempt, .complete = PT_RECORD_COMPLETE};
    record.crc = crc32(&record, offsetof(FlashRecord, crc));
    write->stage = PT_JOURNAL_SCAN;
    write->page = journal->count ? journal->page[0] : 0;
    write->id = attempt->id;
    write->index = 0U;
    memcpy(write->words, &record, sizeof record);
    return true;
}

bool pt_journal_find_slot(const PtJournal *journal, const PtFlash *flash, PtJournalWrite *write)
{
    FlashRecord record;
    write->offset = offset_at(write->page, write->index);
    if (!flash->read(flash->context, write->offset, &record, sizeof record)) {
        return false;
    }
    if (erased(&record)) {
        write->index = 0U;
        write->stage = PT_JOURNAL_PROGRAM;
    } else if (++write->index == RECORDS_PER_PAGE) {
        write->page ^= 1U;
        for (uint8_t recent = 0; recent < journal->count; ++recent) {
            if (journal->page[recent] == write->page) {
                return false;
            }
        }
        write->offset = offset_at(write->page, 0U);
        write->index = 0U;
        write->stage = PT_JOURNAL_ERASE;
    }
    return true;
}

bool pt_journal_commit(PtJournal *journal, const PtFlash *flash, const PtJournalWrite *write)
{
    FlashRecord record;
    if (!flash->read(flash->context, write->offset, &record, sizeof record) || !valid(&record)
        || record.attempt.id != write->id) {
        return false;
    }
    remember(journal, &record.attempt, write->page);
    return true;
}
#endif
