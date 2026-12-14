#pragma once

#include <stddef.h>
#include <stdint.h>

#ifndef EXTENT_MAP_SLOTS
#define EXTENT_MAP_SLOTS 4
#endif

#ifndef EXTENT_MAP_CAP
#define EXTENT_MAP_CAP 256
#endif

struct ExtentEntry {
    uint32_t fileCluster;  // 0-based logical cluster index in file
    uint32_t diskCluster;  // physical cluster number (>= 2)
};

struct ExtentMap {
    int      fd;
    bool     exact;            // true = all discontinuities recorded; false = compacted checkpoints
    uint16_t count;            // entries in entries[] (1..EXTENT_MAP_CAP)
    uint32_t scannedClusters;  // logical clusters scanned so far (last index = scannedClusters - 1)
    uint32_t lastDiskCluster;  // physical cluster at index (scannedClusters - 1)
    uint32_t stride;           // min logical spacing in checkpoint mode
    uint32_t lruTick;
    ExtentEntry entries[EXTENT_MAP_CAP];
};

// Returns: 1 = valid next cluster written to *next, 0 = EOC/EOF, -1 = error
using FatNextFn = int (*)(void* ctx, uint32_t cur, uint32_t* next);

class ExtentMapPool {
public:
    ExtentMapPool() { resetAll(); }

    void resetAll() {
        m_tick = 0;
        for (size_t i = 0; i < EXTENT_MAP_SLOTS; ++i) {
            m_slots[i].fd = -1;
            m_slots[i].exact = true;
            m_slots[i].count = 0;
            m_slots[i].scannedClusters = 0;
            m_slots[i].lastDiskCluster = 0;
            m_slots[i].stride = 1;
            m_slots[i].lruTick = 0;
        }
    }

    void invalidate(int fd) {
        for (size_t i = 0; i < EXTENT_MAP_SLOTS; ++i) {
            if (m_slots[i].fd == fd) {
                m_slots[i].fd = -1;
                m_slots[i].count = 0;
                m_slots[i].scannedClusters = 0;
            }
        }
    }

    bool has(int fd) const {
        for (size_t i = 0; i < EXTENT_MAP_SLOTS; ++i) {
            if (m_slots[i].fd == fd) {
                return true;
            }
        }
        return false;
    }

    const ExtentMap* find(int fd) const {
        for (size_t i = 0; i < EXTENT_MAP_SLOTS; ++i) {
            if (m_slots[i].fd == fd) {
                return &m_slots[i];
            }
        }
        return nullptr;
    }

    bool resolve(int fd,
                 uint32_t firstCluster,
                 uint32_t targetCluster,
                 FatNextFn fatNext,
                 void* ctx,
                 uint32_t* outCluster) {
        if (fd < 0 || firstCluster < 2 || !fatNext || !outCluster) {
            return false;
        }

        ExtentMap* m = acquireSlot(fd, firstCluster);

        if (targetCluster < m->scannedClusters) {
            uint16_t idx = findEntry(m, targetCluster);
            uint32_t delta = targetCluster - m->entries[idx].fileCluster;
            if (m->exact) {
                *outCluster = m->entries[idx].diskCluster + delta;
                return true;
            }
            uint32_t cur = m->entries[idx].diskCluster;
            for (uint32_t i = 0; i < delta; ++i) {
                if (fatNext(ctx, cur, &cur) <= 0) {
                    return false;
                }
            }
            *outCluster = cur;
            return true;
        }

        uint32_t cur = m->lastDiskCluster;
        for (uint32_t c = m->scannedClusters; c <= targetCluster; ++c) {
            uint32_t next = 0;
            if (fatNext(ctx, cur, &next) <= 0) {
                return false;
            }

            if (next != cur + 1) {
                if (m->exact) {
                    if (m->count == EXTENT_MAP_CAP) {
                        compact(m);
                        if (c - m->entries[m->count - 1].fileCluster >= m->stride) {
                            m->entries[m->count++] = {c, next};
                        }
                    } else {
                        m->entries[m->count++] = {c, next};
                    }
                } else {
                    if (c - m->entries[m->count - 1].fileCluster >= m->stride) {
                        if (m->count == EXTENT_MAP_CAP) {
                            compact(m);
                        }
                        m->entries[m->count++] = {c, next};
                    }
                }
            } else if (!m->exact) {
                if (c - m->entries[m->count - 1].fileCluster >= m->stride) {
                    if (m->count == EXTENT_MAP_CAP) {
                        compact(m);
                    }
                    m->entries[m->count++] = {c, next};
                }
            }

            cur = next;
            m->lastDiskCluster = cur;
            m->scannedClusters = c + 1;
        }

        *outCluster = cur;
        return true;
    }

private:
    ExtentMap m_slots[EXTENT_MAP_SLOTS];
    uint32_t m_tick;

    static void initSlot(ExtentMap* m, int fd, uint32_t firstCluster, uint32_t tick) {
        m->fd = fd;
        m->exact = true;
        m->count = 1;
        m->scannedClusters = 1;
        m->lastDiskCluster = firstCluster;
        m->stride = 1;
        m->lruTick = tick;
        m->entries[0] = {0, firstCluster};
    }

    ExtentMap* acquireSlot(int fd, uint32_t firstCluster) {
        uint32_t tick = ++m_tick;
        for (size_t i = 0; i < EXTENT_MAP_SLOTS; ++i) {
            if (m_slots[i].fd == fd) {
                m_slots[i].lruTick = tick;
                if (m_slots[i].count == 0 || m_slots[i].entries[0].diskCluster != firstCluster) {
                    initSlot(&m_slots[i], fd, firstCluster, tick);
                }
                return &m_slots[i];
            }
        }

        size_t victim = 0;
        for (size_t i = 0; i < EXTENT_MAP_SLOTS; ++i) {
            if (m_slots[i].fd == -1) {
                victim = i;
                break;
            }
            if (m_slots[i].lruTick < m_slots[victim].lruTick) {
                victim = i;
            }
        }

        initSlot(&m_slots[victim], fd, firstCluster, tick);
        return &m_slots[victim];
    }

    static uint16_t findEntry(const ExtentMap* m, uint32_t targetCluster) {
        uint16_t lo = 0;
        uint16_t hi = m->count;
        while (lo + 1 < hi) {
            uint16_t mid = lo + (hi - lo) / 2;
            if (m->entries[mid].fileCluster <= targetCluster) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        return lo;
    }

    static void compact(ExtentMap* m) {
        uint16_t writeIdx = 1;
        for (uint16_t i = 2; i < m->count; i += 2) {
            m->entries[writeIdx++] = m->entries[i];
        }
        m->count = writeIdx;
        m->exact = false;
        m->stride = (m->stride < 2) ? 2 : (m->stride * 2);
    }
};
