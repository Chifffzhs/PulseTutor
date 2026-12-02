#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "pt_journal.h"

typedef struct {
    uint8_t data[PT_JOURNAL_PAGES * PT_JOURNAL_PAGE_BYTES];
    unsigned writes_before_failure;
    unsigned erase_count;
} Memory;

static bool read_bytes(void *context, uint32_t offset, void *result, uint32_t length)
{
    Memory *memory = context;
    assert(offset <= sizeof memory->data && length <= sizeof memory->data - offset);
    memcpy(result, memory->data + offset, length);
    return true;
}

static bool program(void *context, uint32_t offset, uint64_t doubleword)
{
    Memory *memory = context;
    assert(offset % sizeof doubleword == 0);
    assert(offset <= sizeof memory->data - sizeof doubleword);
    if (memory->writes_before_failure == 0) {
        return false;
    }
    --memory->writes_before_failure;
    const uint8_t *bytes = (const uint8_t *)&doubleword;
    for (unsigned i = 0; i < sizeof doubleword; ++i) {
        assert(memory->data[offset + i] == 0xffU);
        memory->data[offset + i] = bytes[i];
    }
    return true;
}

static bool erase_page(void *context, uint8_t page)
{
    Memory *memory = context;
    assert(page < PT_JOURNAL_PAGES);
    ++memory->erase_count;
    memset(memory->data + page * PT_JOURNAL_PAGE_BYTES, 0xff, PT_JOURNAL_PAGE_BYTES);
    return true;
}

static void check_recent(const PtJournal *journal, uint32_t newest)
{
    assert(journal->count == PT_RECENT_ATTEMPTS);
    assert(journal->newest == newest);
    for (unsigned i = 0; i < journal->count; ++i) {
        assert(journal->attempts[i].id == newest - i);
        assert(journal->attempts[i].bpm == 104);
    }
}

int main(void)
{
    Memory memory = {.writes_before_failure = 1024};
    memset(memory.data, 0xff, sizeof memory.data);
    const PtFlash flash = {.context = &memory, .read = read_bytes, .program = program,
                          .erase_page = erase_page};
    PtJournal journal;
    assert(pt_journal_load(&journal, &flash) && journal.count == 0);

    PtAttempt item = {.bpm = 104, .hit = {PT_ON}, .offset_ms = {-3}};
    for (uint32_t id = 1; id <= 42; ++id) {
        item.id = id;
        assert(pt_journal_append(&journal, &flash, &item));
    }
    check_recent(&journal, 42);

    const Memory before_rotation = memory;
    item.id = 43;
    for (unsigned cutoff = 0; cutoff < PT_RECORD_BYTES / sizeof(uint64_t); ++cutoff) {
        memory = before_rotation;
        assert(pt_journal_load(&journal, &flash));
        memory.writes_before_failure = cutoff;
        assert(!pt_journal_append(&journal, &flash, &item));
        assert(pt_journal_load(&journal, &flash));
        check_recent(&journal, 42);
    }

    memory.writes_before_failure = 1024;
    assert(pt_journal_append(&journal, &flash, &item));
    assert(!pt_journal_append(&journal, &flash, &item));
    for (uint32_t id = 44; id <= 98; ++id) {
        item.id = id;
        assert(pt_journal_append(&journal, &flash, &item));
    }
    assert(memory.erase_count >= 2U);
    assert(pt_journal_load(&journal, &flash));
    check_recent(&journal, 98);
    assert(journal.attempts[0].offset_ms[0] == -3);
    puts("PulseTutor Flash journal rotation, CRC and 6 interrupted writes passed.");
    return 0;
}
