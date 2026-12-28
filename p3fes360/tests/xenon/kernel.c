// The calls of the console's kernel that a program without video and sound makes, for running code built by the
// console's own compiler under qemu-system-ppc64 (run.py). It answers; it does not imitate: files are in memory, threads
// take turns when one waits, and nothing here says how the real kernel behaves.
#include <stdarg.h>
#include <stddef.h>
#include <string.h>

#include "xsdk/kernel.h"

long k_hcall(long number, long a, long b, long c, long d);
void k_run(uint32_t entry, uint32_t stack);

enum { H_PUT_TERM_CHAR = 0x58, LOG_HANDLE = 0x10 };

static void put(const char *s, uint32_t n) {
    while (n) {
        const uint32_t k = n < 8 ? n : 8;
        union { char c[8]; long long all; } w = {.all = 0};
        for (uint32_t i = 0; i < k; i++) w.c[i] = s[i];
        // The two words of text are whole registers; this function's arguments pass them as they are.
        register long r3 __asm__("3") = H_PUT_TERM_CHAR;
        register long r4 __asm__("4") = 0;
        register long r5 __asm__("5") = (long)k;
        register long long r6 __asm__("6") = w.all;
        register long long r7 __asm__("7") = 0;
        __asm__ volatile("sc 1" : "+r"(r3), "+r"(r4), "+r"(r5), "+r"(r6), "+r"(r7) :
                         : "0", "8", "9", "10", "11", "12", "ctr", "xer", "cr0", "cr1", "memory");
        if (r3 == 1) continue;  // H_BUSY: the terminal is full
        s += k;
        n -= k;
    }
}
static void say(const char *s) { put(s, strlen(s)); }
static void hex(uint32_t v) {
    char t[9];
    for (int i = 7; i >= 0; i--, v >>= 4) t[i] = "0123456789abcdef"[v & 15];
    t[8] = ' ';
    put(t, 9);
}
static void __attribute__((noreturn)) stop(int status) {
    say("\n@@exit ");
    hex((uint32_t)status);
    say("\n");
    for (;;) {
    }
}

void k_fault(uint32_t vector, uint32_t at, uint32_t address, uint32_t lr) {
    say("\n@@fault: vector ");
    hex(vector);
    say("at ");
    hex(at);
    say("address ");
    hex(address);
    say("lr ");
    hex(lr);
    stop(0xFA);
}
void k_no_import(uint32_t index, uint32_t lr) {
    say("\n@@no import: ");
    hex(index);
    say("from ");
    hex(lr);
    stop(0xFB);
}

// Patched in by run.py.
uint32_t k_entry __attribute__((section(".data"))) = 1;
char k_ExLoadedCommandLine[1024] __attribute__((section(".data"))) = "x";
char k_ExLoadedImageName[] = "\\Device\\Harddisk0\\Partition1\\test.xex";

// Memory, from here up; a block given back goes to the next that asks for its size.
static uint32_t top = 0x90000000u;
enum { BLOCKS = 1024 };
static struct { uint32_t base, bytes, taken; } blocks[BLOCKS];
enum { MEMORY_END = 0xB0000000u, STACK_TOP = 0xBFFFFF00u };  // the stack has 256 MB


NTSTATUS k_MmQueryStatistics(MM_QUERY_STATISTICS_RESULT *s) {
    const uint32_t size = s->size;
    memset(s, 0, sizeof *s);
    s->size = size;
    s->title.available_pages = 128u * 1024 * 1024 / 4096;
    return 0;
}
NTSTATUS k_NtAllocateVirtualMemory(void **base, uint32_t *bytes, uint32_t type, uint32_t protect, uint32_t debug) {
    (void)type, (void)protect, (void)debug;
    if (*base) return 0;  // a commit of what was reserved: the memory is there and zero
    const uint32_t n = (*bytes + 0xFFFFu) & ~0xFFFFu;
    for (uint32_t i = 0; i < BLOCKS; i++)
        if (!blocks[i].taken && blocks[i].bytes == n) {
            blocks[i].taken = 1;
            memset((void *)blocks[i].base, 0, n);
            *base = (void *)blocks[i].base;
            *bytes = n;
            return 0;
        }
    if (n > MEMORY_END - top) return (NTSTATUS)0xC0000017;
    for (uint32_t i = 0; i < BLOCKS; i++)
        if (!blocks[i].bytes) {
            blocks[i].base = top, blocks[i].bytes = n, blocks[i].taken = 1;
            break;
        }
    *base = (void *)top;
    *bytes = n;
    top += n;
    return 0;
}
NTSTATUS k_NtFreeVirtualMemory(void **base, uint32_t *bytes, uint32_t type, uint32_t debug) {
    (void)debug;
    if (type == MEM_DECOMMIT) memset(*base, 0, *bytes);
    else
        for (uint32_t i = 0; i < BLOCKS; i++)
            if (blocks[i].bytes && blocks[i].base == (uint32_t)*base) blocks[i].taken = 0;
    return 0;
}

// Threads, on one processor, switched only where one waits.
enum { THREADS = 64, OBJECTS = 512, TLS = 64, OBJECT_BASE = 0x1000 };
enum { FREE, THREAD, SEMAPHORE, EVENT };
typedef struct { uint32_t sp, id, ended; void *tls[TLS]; } Thread;
typedef struct { uint32_t kind; int32_t count, automatic; Thread *thread; } Object;
static Thread threads[THREADS], *self = &threads[0];
static uint32_t thread_count = 1;
static Object objects[OBJECTS];
void *k_region[128];  // r13: the console's code finds its thread at 0x100
void k_swap(uint32_t *keep, uint32_t to);

static void turn(void) {
    static uint32_t idle;
    for (uint32_t i = 1; i <= THREADS; i++) {
        Thread *t = &threads[(uint32_t)(self - threads + i) % THREADS];
        if (t >= threads + thread_count || t->ended) continue;
        if (t == self) return;
        Thread *was = self;
        self = t;
        k_region[0x100 / 4] = t;
        k_swap(&was->sp, t->sp);
        return;
    }
    if (++idle == 1) say("\n@@every thread has ended\n"), stop(0xFC);
}
static uint32_t new_object(uint32_t kind) {
    for (uint32_t i = 0; i < OBJECTS; i++)
        if (!objects[i].kind) return objects[i] = (Object){.kind = kind}, i;
    say("\n@@no room for another object\n"), stop(0xFD);
}
static Object *object(HANDLE h) {
    const uint32_t i = (uint32_t)h - OBJECT_BASE;
    return i < OBJECTS && objects[i].kind ? &objects[i] : NULL;
}

static struct { void (*run)(void *, void *); void *start, *context; } begin[THREADS];
static void first_steps(void) {
    const uint32_t i = (uint32_t)(self - threads);
    begin[i].run(begin[i].start, begin[i].context);
    say("\n@@a thread returned\n"), stop(0xFC);
}
NTSTATUS k_ExCreateThread(HANDLE *handle, uint32_t stack, uint32_t *id, void *startup, void *start, void *context, uint32_t flags) {
    (void)flags;
    if (thread_count == THREADS) return (NTSTATUS)0xC0000017;
    void *base = NULL;
    uint32_t bytes = stack < 0x100000 ? 0x100000 : stack;
    if (k_NtAllocateVirtualMemory(&base, &bytes, 0, 0, 0) < 0) return (NTSTATUS)0xC0000017;
    const uint32_t i = thread_count++;
    begin[i].run = (void (*)(void *, void *))startup, begin[i].start = start, begin[i].context = context;
    uint32_t *frame = (uint32_t *)((uint32_t)base + bytes - 64 - 592);
    memset(frame, 0, 592 + 64);
    frame[1] = (uint32_t)first_steps;
    threads[i].sp = (uint32_t)frame;
    if (id) *id = i;
    const uint32_t o = new_object(THREAD);
    objects[o].thread = &threads[i];
    *(uint32_t *)handle = OBJECT_BASE + o;
    return 0;
}
void k_ExTerminateThread(uint32_t status) {
    (void)status;
    self->ended = 1;
    for (;;) turn();
}
NTSTATUS k_KeSetAffinityThread(void *thread, uint32_t mask, uint32_t *previous) { return (void)thread, (void)mask, *previous = 1, 0; }
NTSTATUS k_NtYieldExecution(void) { return turn(), 0; }
static uint64_t ticks(void) {
    uint64_t t;
    __asm__ volatile("mftb %0" : "=r"(t));
    return t;
}
enum { TICKS_A_MICROSECOND = 512 };  // qemu's time base
static uint64_t deadline(const int64_t *interval) {
    return interval ? ticks() + (uint64_t)(*interval < 0 ? -*interval : 0) * TICKS_A_MICROSECOND / 10 : ~0ull;
}
NTSTATUS k_KeDelayExecutionThread(uint32_t mode, uint32_t alertable, const int64_t *interval) {
    (void)mode, (void)alertable;
    const uint64_t end = deadline(interval);
    do turn();
    while (ticks() < end);
    return 0;
}
NTSTATUS k_NtWaitForSingleObjectEx(HANDLE h, uint32_t mode, uint32_t alertable, const int64_t *timeout) {
    (void)mode, (void)alertable;
    const uint64_t end = deadline(timeout);
    for (;; turn()) {
        Object *o = object(h);
        if (!o) return (NTSTATUS)0xC0000008;
        if (o->kind == THREAD ? o->thread->ended : o->count > 0) {
            if (o->kind == SEMAPHORE || (o->kind == EVENT && o->automatic)) o->count--;
            return 0;
        }
        if (ticks() >= end) return 0x102;
    }
}
NTSTATUS k_NtCreateSemaphore(HANDLE *h, const OBJECT_ATTRIBUTES *attributes, int32_t count, int32_t limit) {
    (void)attributes, (void)limit;
    const uint32_t o = new_object(SEMAPHORE);
    objects[o].count = count;
    *(uint32_t *)h = OBJECT_BASE + o;
    return 0;
}
NTSTATUS k_NtReleaseSemaphore(HANDLE h, int32_t n, int32_t *previous) {
    Object *o = object(h);
    if (!o) return (NTSTATUS)0xC0000008;
    if (previous) *previous = o->count;
    return o->count += n, 0;
}
NTSTATUS k_NtCreateEvent(HANDLE *h, const OBJECT_ATTRIBUTES *attributes, uint32_t type, uint32_t set) {
    (void)attributes;
    const uint32_t o = new_object(EVENT);
    objects[o].automatic = type == SYNCHRONIZATION_EVENT;
    objects[o].count = set != 0;
    *(uint32_t *)h = OBJECT_BASE + o;
    return 0;
}
NTSTATUS k_NtSetEvent(HANDLE h, int32_t *previous) {
    Object *o = object(h);
    if (!o) return (NTSTATUS)0xC0000008;
    if (previous) *previous = o->count;
    return o->count = 1, 0;
}
NTSTATUS k_NtDuplicateObject(HANDLE source, HANDLE *copy, uint32_t options) {
    (void)source, (void)options;  // xsdk asks it for the calling thread alone
    const uint32_t o = new_object(THREAD);
    objects[o].thread = self;
    *(uint32_t *)copy = OBJECT_BASE + o;
    return 0;
}

static uint32_t tls_used = 1;
uint32_t k_KeTlsAlloc(void) { return tls_used < TLS ? tls_used++ : 0xFFFFFFFFu; }
uint32_t k_KeTlsFree(uint32_t slot) { return self->tls[slot] = NULL, 1; }
void *k_KeTlsGetValue(uint32_t slot) { return self->tls[slot]; }
uint32_t k_KeTlsSetValue(uint32_t slot, void *value) { return self->tls[slot] = value, 1; }

// opaque: owner and depth, in the words the kernel keeps for itself.
void k_RtlInitializeCriticalSection(RTL_CRITICAL_SECTION *s) { memset(s, 0, sizeof *s); }
uint32_t k_RtlTryEnterCriticalSection(RTL_CRITICAL_SECTION *s) {
    if (s->opaque[1] && s->opaque[0] != (uint32_t)self) return 0;
    s->opaque[0] = (uint32_t)self;
    return ++s->opaque[1], 1;
}
void k_RtlEnterCriticalSection(RTL_CRITICAL_SECTION *s) {
    while (!k_RtlTryEnterCriticalSection(s)) turn();
}
void k_RtlLeaveCriticalSection(RTL_CRITICAL_SECTION *s) { s->opaque[1]--; }

// Files, in memory: each has a place of its own of 60 MB. run.py puts the ones it was given in the first, found by the
// end of their names; a name without a dot is a folder, and there.
enum { FILES = 30, FILE_SPACE = 0x03C00000, FILE_BASE = 0x08000000, FILE_HANDLE = 0x100, FOLDER_HANDLE = 0x20 };
typedef struct { char name[256]; uint32_t size, used; } File;
File k_files[FILES] __attribute__((section(".data"))) = {{"", 0, 0}};
static uint32_t name_of(const OBJECT_ATTRIBUTES *a, char *out) {
    uint32_t n = a->name->length < 255 ? a->name->length : 255;
    memcpy(out, a->name->pointer, n);
    out[n] = 0;
    return n;
}
static int folder(const char *n) {
    const char *end = n;
    for (; *n; n++)
        if (*n == '\\') end = n + 1;
    return !strchr(end, '.');
}
static int find(const char *name) {
    const uint32_t n = strlen(name);
    for (int i = 0; i < FILES; i++) {
        const uint32_t m = strlen(k_files[i].name);
        if (k_files[i].used && (k_files[i].used == 2 ? m <= n && !strcmp(name + n - m, k_files[i].name) : !strcmp(name, k_files[i].name))) return i;
    }
    return -1;
}
static uint8_t *data(int i) { return (uint8_t *)(FILE_BASE + (uint32_t)i * FILE_SPACE); }
static int file_of(HANDLE h) {
    const uint32_t i = (uint32_t)h - FILE_HANDLE;
    return i < FILES ? (int)i : -1;
}
NTSTATUS k_NtCreateFile(HANDLE *handle, uint32_t access, const OBJECT_ATTRIBUTES *attributes, IO_STATUS_BLOCK *io,
                        const uint64_t *room, uint32_t file_attributes, uint32_t share, uint32_t how, uint32_t options) {
    (void)room, (void)file_attributes, (void)share, (void)access;
    static int log_open;
    char name[256];
    const uint32_t n = name_of(attributes, name);
    if (!log_open && n > 4 && !strcmp(name + n - 4, ".log")) {  // xsdk's, opened before anything else
        log_open = 1;
        *(uint32_t *)handle = LOG_HANDLE;
        return io->status = 0;
    }
    if ((options & FILE_DIRECTORY_FILE) || folder(name)) return *(uint32_t *)handle = FOLDER_HANDLE, io->status = 0;
    int i = find(name);
    if (i < 0) {
        if (how == FILE_OPEN || how == FILE_OVERWRITE) return io->status = (NTSTATUS)0xC0000034;
        for (i = 0; i < FILES && k_files[i].used; i++) {
        }
        if (i == FILES) return io->status = (NTSTATUS)0xC000007F;
        strcpy(k_files[i].name, name);
        k_files[i].used = 1, k_files[i].size = 0;
    } else if (how == FILE_CREATE) {
        return io->status = (NTSTATUS)0xC0000035;
    } else if (how == FILE_OVERWRITE_IF || how == FILE_OVERWRITE) {
        k_files[i].size = 0;
    }
    *(uint32_t *)handle = FILE_HANDLE + (uint32_t)i;
    return io->status = 0;
}
NTSTATUS k_NtWriteFile(HANDLE file, HANDLE event, void *apc, void *context, IO_STATUS_BLOCK *io, const void *buffer,
                       uint32_t bytes, const uint64_t *offset) {
    (void)event, (void)apc, (void)context;
    const int i = file_of(file);
    if ((uint32_t)file == LOG_HANDLE) put(buffer, bytes);
    else if (i < 0 || !offset || *offset + bytes > FILE_SPACE) return io->status = (NTSTATUS)0xC000007F;
    else {
        memcpy(data(i) + *offset, buffer, bytes);
        if (*offset + bytes > k_files[i].size) k_files[i].size = (uint32_t)*offset + bytes;
    }
    io->information = bytes;
    return io->status = 0;
}
NTSTATUS k_NtReadFile(HANDLE file, HANDLE event, void *apc, void *context, IO_STATUS_BLOCK *io, void *buffer, uint32_t bytes,
                      const uint64_t *offset) {
    (void)event, (void)apc, (void)context;
    const int i = file_of(file);
    if (i < 0 || !offset) return io->status = (NTSTATUS)0xC0000008;
    io->information = 0;
    if (*offset >= k_files[i].size) return io->status = (NTSTATUS)0xC0000011;
    const uint32_t left = k_files[i].size - (uint32_t)*offset, n = bytes < left ? bytes : left;
    memcpy(buffer, data(i) + *offset, n);
    io->information = n;
    return io->status = 0;
}
NTSTATUS k_NtFlushBuffersFile(HANDLE file, IO_STATUS_BLOCK *io) { return (void)file, io->status = 0; }
static void describe(int i, FILE_NETWORK_OPEN_INFORMATION *out) {
    memset(out, 0, sizeof *out);
    out->attributes = i < 0 ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (i >= 0) out->end_of_file = out->allocation_size = k_files[i].size;
}
NTSTATUS k_NtQueryInformationFile(HANDLE file, IO_STATUS_BLOCK *io, void *information, uint32_t bytes, uint32_t what) {
    if (what != FILE_NETWORK_OPEN_INFORMATION_CLASS || bytes < sizeof(FILE_NETWORK_OPEN_INFORMATION)) return io->status = (NTSTATUS)0xC0000003;
    describe(file_of(file), information);
    return io->status = 0;
}
NTSTATUS k_NtSetInformationFile(HANDLE file, IO_STATUS_BLOCK *io, const void *information, uint32_t bytes, uint32_t what) {
    (void)bytes;
    const int i = file_of(file);
    if (i >= 0 && what == FILE_END_OF_FILE_INFORMATION_CLASS) k_files[i].size = (uint32_t)((const FILE_END_OF_FILE_INFORMATION *)information)->end_of_file;
    if (i >= 0 && what == FILE_DISPOSITION_INFORMATION_CLASS) k_files[i].used = 0;
    return io->status = 0;
}
NTSTATUS k_NtQueryFullAttributesFile(const OBJECT_ATTRIBUTES *attributes, FILE_NETWORK_OPEN_INFORMATION *information) {
    char name[256];
    name_of(attributes, name);
    const int i = find(name);
    if (i < 0 && !folder(name)) return (NTSTATUS)0xC0000034;
    describe(i, information);
    return 0;
}
NTSTATUS k_NtClose(HANDLE h) {
    Object *o = object(h);
    if (o) o->kind = FREE;
    return 0;
}

void k_main(void) {
    k_region[0x100 / 4] = self;
    k_run(k_entry, STACK_TOP);
}

uint64_t k_KeQueryPerformanceFrequency(void) { return 512000000u; }  // qemu's time base
void k_KeQuerySystemTime(uint64_t *time) { *time = 0x01DC000000000000ull; }
uint32_t k_GetTimeZoneInformation(TIME_ZONE_INFORMATION *info) { return memset(info, 0, sizeof *info), 0; }
NTSTATUS k_ExGetXConfigSetting(uint16_t category, uint16_t setting, void *buffer, uint16_t bytes, uint16_t *required) {
    (void)category, (void)setting;
    if (required) *required = 0;
    if (buffer) memset(buffer, 0, bytes);
    return (NTSTATUS)0xC00000F0;
}
void k_ExRegisterTitleTerminateNotification(void *registration, uint32_t create) { (void)registration, (void)create; }
void k_XexUnloadImageAndExitThread(void *module, uint32_t status) { (void)module, stop((int)status); }
void k_XamLoaderTerminateTitle(void) { stop(0); }
uint32_t k_XamLoaderLaunchTitle(const char *path, uint32_t flags) { (void)path, (void)flags, stop(0); }
NTSTATUS k_NtQueryDirectoryFile(HANDLE file, HANDLE event, void *apc, void *context, IO_STATUS_BLOCK *io,
                                FILE_DIRECTORY_INFORMATION *information, uint32_t bytes, const ANSI_STRING *name, uint32_t restart) {
    (void)file, (void)event, (void)apc, (void)context, (void)information, (void)bytes, (void)name, (void)restart;
    return io->status = STATUS_NO_MORE_FILES;  // folders hold nothing to list
}
