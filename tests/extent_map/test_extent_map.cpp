#include "extent_map.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

struct MockFat {
    std::vector<uint32_t> nextCluster;
    uint64_t fatCalls = 0;

    static int fatNext(void* vctx, uint32_t cur, uint32_t* next) {
        MockFat* self = reinterpret_cast<MockFat*>(vctx);
        self->fatCalls++;
        if (cur >= self->nextCluster.size()) {
            return -1;
        }
        uint32_t v = self->nextCluster[cur];
        if (v == 0) {
            return 0;  // EOC
        }
        *next = v;
        return 1;
    }
};

static std::vector<uint32_t> buildFragmentedChain(
    MockFat& fat,
    const std::vector<std::pair<uint32_t, uint32_t>>& runs) {
    uint32_t maxCluster = 2;
    for (const auto& r : runs) {
        uint32_t end = r.first + r.second;
        if (end > maxCluster) {
            maxCluster = end;
        }
    }
    if (fat.nextCluster.size() <= maxCluster + 1) {
        fat.nextCluster.resize(maxCluster + 2, 0);
    }

    std::vector<uint32_t> expected;
    uint32_t prev = 0;
    for (const auto& r : runs) {
        for (uint32_t i = 0; i < r.second; ++i) {
            uint32_t c = r.first + i;
            expected.push_back(c);
            if (prev != 0) {
                fat.nextCluster[prev] = c;
            }
            prev = c;
        }
    }
    fat.nextCluster[prev] = 0;  // EOC
    return expected;
}

static void testTwoFragment11GB() {
    MockFat fat;
    // 11.2 GB @ 128 KB clusters = 91,750 clusters in 2 fragments
    const uint32_t frag1Len = 40000;
    const uint32_t frag2Len = 51750;
    std::vector<uint32_t> expected = buildFragmentedChain(fat, {
        {100, frag1Len},
        {60000, frag2Len},
    });
    assert(expected.size() == 91750);

    ExtentMapPool pool;
    uint32_t out = 0;

    // Seek to end (cluster 91749) -> scans 91749 steps once
    assert(pool.resolve(0, expected[0], 91749, MockFat::fatNext, &fat, &out));
    assert(out == expected[91749]);
    assert(fat.fatCalls == 91749);

    const ExtentMap* m = pool.find(0);
    assert(m != nullptr);
    assert(m->exact);
    assert(m->count == 2);

    // Backward seeks must hit RAM with 0 FAT calls
    fat.fatCalls = 0;
    uint32_t probes[] = {0, 1, 1600, 39999, 40000, 40001, 72000, 91749};
    for (uint32_t idx : probes) {
        assert(pool.resolve(0, expected[0], idx, MockFat::fatNext, &fat, &out));
        assert(out == expected[idx]);
    }
    assert(fat.fatCalls == 0);
}

static void testExact256Fragments() {
    MockFat fat;
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    for (uint32_t i = 0; i < 256; ++i) {
        runs.push_back({10 + i * 10, 4});
    }
    std::vector<uint32_t> expected = buildFragmentedChain(fat, runs);

    ExtentMapPool pool;
    uint32_t out = 0;
    uint32_t last = (uint32_t)expected.size() - 1;
    assert(pool.resolve(1, expected[0], last, MockFat::fatNext, &fat, &out));
    assert(out == expected[last]);

    const ExtentMap* m = pool.find(1);
    assert(m != nullptr);
    assert(m->exact);
    assert(m->count == 256);

    fat.fatCalls = 0;
    for (uint32_t i = 0; i < expected.size(); i += 7) {
        assert(pool.resolve(1, expected[0], i, MockFat::fatNext, &fat, &out));
        assert(out == expected[i]);
    }
    assert(fat.fatCalls == 0);
}

static void testCompacted1000Fragments() {
    MockFat fat;
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    for (uint32_t i = 0; i < 1000; ++i) {
        runs.push_back({10 + i * 10, 3});
    }
    std::vector<uint32_t> expected = buildFragmentedChain(fat, runs);

    ExtentMapPool pool;
    uint32_t out = 0;
    uint32_t last = (uint32_t)expected.size() - 1;
    assert(pool.resolve(2, expected[0], last, MockFat::fatNext, &fat, &out));
    assert(out == expected[last]);

    const ExtentMap* m = pool.find(2);
    assert(m != nullptr);
    assert(!m->exact);
    assert(m->count <= EXTENT_MAP_CAP);

    // Every random seek must still return the exact cluster with bounded FAT calls
    for (uint32_t i = 0; i < expected.size(); i += 13) {
        fat.fatCalls = 0;
        assert(pool.resolve(2, expected[0], i, MockFat::fatNext, &fat, &out));
        assert(out == expected[i]);
        assert(fat.fatCalls <= m->stride * 4);
    }
}

static void testLruAndLifecycle() {
    MockFat fat;
    std::vector<uint32_t> expected = buildFragmentedChain(fat, {{10, 10}, {50, 10}});

    ExtentMapPool pool;
    uint32_t out = 0;
    for (int fd = 0; fd < 6; ++fd) {
        assert(pool.resolve(fd, expected[0], 15, MockFat::fatNext, &fat, &out));
        assert(out == expected[15]);
    }
    // Slots 0 and 1 should have been evicted by LRU (EXTENT_MAP_SLOTS = 4)
    assert(!pool.has(0));
    assert(!pool.has(1));
    assert(pool.has(2));
    assert(pool.has(5));

    pool.invalidate(2);
    assert(!pool.has(2));

    pool.resetAll();
    for (int fd = 0; fd < 6; ++fd) {
        assert(!pool.has(fd));
    }
}

int main() {
    testTwoFragment11GB();
    testExact256Fragments();
    testCompacted1000Fragments();
    testLruAndLifecycle();
    std::printf("All extent_map tests passed!\n");
    return 0;
}
