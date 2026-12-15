#pragma once
// Whether the driver's pipeline cache is kept between runs, and whether a
// blob read back from disk may be handed to the driver at all. The rules
// alone, with no device and no driver in them (tests/pipeline_cache_test.cpp);
// pipeline.cpp applies them.
//
// A Mali's cache was not kept from October 2026 on, on a word: "known driver
// deadlocks" (6089570, 371b5ef, 635e298). What 6089570 fixed was a hang at
// 97% of the boot compile on one Mali-G68 MC4 (a Dimensity 920 kind of chip),
// and the one change took away both the cache and the lock every pipeline
// creation then waited on, with no log saying which of the two hung and no
// driver version recorded. The cache within a run came back the same day
// (635e298) and has worked on Malis since -- a Galaxy A35's log has pipelines
// found "out of the pipeline cache" -- while reading it back from disk stayed
// off without a log of it ever failing. None has turned up since: no report,
// in the repository or in an issue, shows a reloaded cache crashing a Mali or
// being refused by one. Arm's own guidance is to save the cache and load it
// on the next run. A Mali's pipelineCacheUUID changes with every driver
// release (vulkan.gpuinfo.org: Mali-G57 MC2 under r26, r32, r38, r48, r49,
// r54 and r56 has seven), so the driver itself can tell its own blobs.
//
// So a Mali's cache is kept from r38 on, the release the phones reporting
// today run (a Galaxy A35's Mali-G68, r38p1), and not under older ones: the
// Mali-G68 MC4s on vulkan.gpuinfo.org run r26, r32 or r49, which of them hung
// is not known, and the releases before r38 are the ones nothing has been
// tried on since. MW2_PERSIST_PIPELINE_CACHE says otherwise either way: 1
// keeps it under any release, 0 under none.
//
// What is read back is checked before the driver sees it, since a driver need
// not survive a blob it did not write (Roblox's account of shipping Vulkan on
// Android: some read it with memcpy and pointer casts): the runtime's own
// header (pipeline.cpp, ReadCacheFile) names the device, the driver's version
// and its pipelineCacheUUID, and the driver's header at the start of the
// blob, VkPipelineCacheHeaderVersionOne, has to agree with them as well.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace vk::pipeline::cache_rules
{
    constexpr uint32_t kArm = 0x13B5;
    // The first Mali driver release whose cache is kept unasked.
    constexpr uint32_t kFirstKeptMaliRelease = 38;

    // A Mali's driverVersion is VK_MAKE_VERSION(release, patch, 0): r38p1 is
    // 38.1.0.
    constexpr uint32_t MaliRelease(uint32_t driverVersion) { return driverVersion >> 22; }

    struct Keep
    {
        bool keep = true;
        // For the log: why, in a few words.
        const char* why = "";
    };

    // `mali`: an Arm GPU under the runtime that reads the switch (Android).
    // `asked`: MW2_PERSIST_PIPELINE_CACHE as set, null where it is not.
    inline Keep KeepAcrossRuns(bool mali, uint32_t driverVersion, const char* asked)
    {
        if (!mali) return { true, "not a Mali" };
        if (asked && asked[0] == '0' && asked[1] == 0) return { false, "MW2_PERSIST_PIPELINE_CACHE=0" };
        if (asked) return { true, "MW2_PERSIST_PIPELINE_CACHE=1" };
        if (MaliRelease(driverVersion) >= kFirstKeptMaliRelease) return { true, "a Mali driver from r38 on" };
        return { false, "a Mali driver older than r38" };
    }

    // VkPipelineCacheHeaderVersionOne, as the specification lays it out:
    // headerSize, headerVersion, vendorID, deviceID, pipelineCacheUUID.
    constexpr size_t kDriverHeaderBytes = 32;
    constexpr uint32_t kHeaderVersionOne = 1;   // VK_PIPELINE_CACHE_HEADER_VERSION_ONE
    constexpr size_t kUuidBytes = 16;           // VK_UUID_SIZE

    // Null where the blob starts with this device's header; otherwise what
    // is wrong with it, for the log.
    inline const char* DriverHeaderProblem(const uint8_t* data, size_t size, uint32_t vendorID, uint32_t deviceID,
                                           const uint8_t* uuid)
    {
        if (!data || size < kDriverHeaderBytes) return "shorter than the driver's header";
        uint32_t words[4];
        std::memcpy(words, data, sizeof words);
        const uint32_t headerSize = words[0], headerVersion = words[1];
        if (headerSize < kDriverHeaderBytes || headerSize > size) return "the driver's header gives a size it cannot have";
        if (headerVersion != kHeaderVersionOne) return "the driver's header is not version one";
        if (words[2] != vendorID || words[3] != deviceID) return "the driver's header names another device";
        if (std::memcmp(data + 16, uuid, kUuidBytes) != 0) return "the driver's header names another pipelineCacheUUID";
        return nullptr;
    }

    // Mesa's blob, the Switch's NVK's (src/vulkan/runtime/vk_pipeline_cache.c:
    // vk_pipeline_cache_load, vk_common_GetPipelineCacheData; src/util/blob.c):
    // the driver's header, a uint32 count, then each object as an int32 type,
    // a uint32 key size and data size, the key, and the data. Every uint32 is
    // read and written at a multiple of 4 from the blob's start and the data
    // at a multiple of 8, zeros before them where the bytes before end short
    // of one. Mesa copies every object it loads into an allocation of its
    // own, so a blob handed over whole is in the heap twice while it loads.
    constexpr size_t kMesaWordAlign = 4;    // blob_read_uint32 / blob_write_uint32
    constexpr size_t kMesaAlign = 8;        // VK_PIPELINE_CACHE_BLOB_ALIGN
    constexpr size_t kMesaCountBytes = 4;
    constexpr size_t kMesaObjectHeadBytes = 12;

    struct Streamed
    {
        uint64_t objects = 0, chunks = 0;
        // Every object the count names was read.
        bool whole = false;
    };

    // StreamMesaBlob's `read` over a source read a large block at a time,
    // `block(void* to, size_t bytes)` giving how many it read (0 at the end):
    // the blob's objects are four small reads each, and a read of the
    // console's SD card costs about as much small as large (7,203 objects
    // read straight from the file took 5.4 s for 32 MB). A read as large as
    // the buffer goes straight through.
    template <class Block>
    class BufferedReader
    {
    public:
        BufferedReader(Block block, size_t bytes) : m_block(std::move(block)), m_buffer(bytes ? bytes : 1) {}

        bool operator()(void* to, size_t bytes)
        {
            uint8_t* out = static_cast<uint8_t*>(to);
            while (bytes)
            {
                if (m_at == m_have)
                {
                    if (bytes >= m_buffer.size()) return Fill(out, bytes);
                    m_at = 0;
                    m_have = m_block(static_cast<void*>(m_buffer.data()), m_buffer.size());
                    if (!m_have) return false;
                }
                const size_t take = bytes < m_have - m_at ? bytes : m_have - m_at;
                std::memcpy(out, m_buffer.data() + m_at, take);
                m_at += take;
                out += take;
                bytes -= take;
            }
            return true;
        }

    private:
        // Straight into `out`, however many block reads it takes.
        bool Fill(uint8_t* out, size_t bytes)
        {
            while (bytes)
            {
                const size_t got = m_block(static_cast<void*>(out), bytes);
                if (!got) return false;
                out += got;
                bytes -= got;
            }
            return true;
        }

        Block m_block;
        std::vector<uint8_t> m_buffer;
        size_t m_at = 0, m_have = 0;
    };

    // What StreamMesaBlob is told of each object it takes, when nobody asked.
    struct NoSeen
    {
        void operator()(const uint8_t*, const uint8_t*, size_t) const {}
    };

    // A Mesa blob of `size` bytes, read in order by `read(void* to, size_t
    // bytes)` (false past its end; true for no bytes), handed to `take(const
    // uint8_t*, size_t)` as blobs of their own: the same header, a count, and
    // whole objects laid out for where they now are, about `chunkBytes` each
    // (an object larger than that alone). The chunk's buffer is the same one
    // each time. Where the blob ends inside an object, the objects before it
    // are still taken, as Mesa's own load does. `seen(head, key, keySize)` is
    // told of each object as it is read whole, `head` being its 12 bytes
    // (type, key size, data size).
    template <class Read, class Take, class Seen = NoSeen>
    Streamed StreamMesaBlob(size_t size, size_t chunkBytes, Read&& read, Take&& take, Seen&& seen = Seen{})
    {
        Streamed out;
        constexpr size_t kPrefix = kDriverHeaderBytes + kMesaCountBytes;
        uint8_t prefix[kPrefix];
        if (size < kPrefix || !read(prefix, kPrefix)) return out;
        uint32_t count = 0;
        std::memcpy(&count, prefix + kDriverHeaderBytes, kMesaCountBytes);

        std::vector<uint8_t> chunk(prefix, prefix + kPrefix);
        chunk.reserve(chunkBytes < size ? chunkBytes : size);
        uint32_t inChunk = 0;
        const auto flush = [&] {
            if (!inChunk) return;
            std::memcpy(chunk.data() + kDriverHeaderBytes, &inChunk, kMesaCountBytes);
            take(static_cast<const uint8_t*>(chunk.data()), chunk.size());
            out.chunks++;
            chunk.resize(kPrefix);
            inChunk = 0;
        };
        const auto padTo = [](size_t at, size_t align) { return (align - at % align) % align; };

        size_t at = kPrefix;   // in the blob read
        uint32_t i = 0;
        for (; i < count; i++)
        {
            uint8_t skipped[kMesaAlign];
            const size_t headPad = padTo(at, kMesaWordAlign);
            uint8_t head[kMesaObjectHeadBytes];
            if (size - at < headPad + sizeof head || !read(skipped, headPad) || !read(head, sizeof head)) break;
            at += headPad + sizeof head;
            uint32_t keySize = 0, dataSize = 0;
            std::memcpy(&keySize, head + 4, 4);
            std::memcpy(&dataSize, head + 8, 4);
            if (keySize > size - at) break;
            const size_t pad = padTo(at + keySize, kMesaAlign);
            if (pad > size - at - keySize || dataSize > size - at - keySize - pad) break;

            const size_t laidOut =
                (kMesaWordAlign - 1) + sizeof head + keySize + (kMesaAlign - 1) + dataSize;
            if (inChunk && chunk.size() + laidOut > chunkBytes) flush();
            const size_t start = chunk.size();
            const size_t headAt = start + padTo(start, kMesaWordAlign);
            const size_t keyAt = headAt + sizeof head;
            const size_t dataAt = keyAt + keySize + padTo(keyAt + keySize, kMesaAlign);
            chunk.resize(dataAt + dataSize);
            std::memset(chunk.data() + start, 0, headAt - start);
            std::memcpy(chunk.data() + headAt, head, sizeof head);
            std::memset(chunk.data() + keyAt + keySize, 0, dataAt - keyAt - keySize);
            if (!read(chunk.data() + keyAt, keySize) || !read(skipped, pad) ||
                !read(chunk.data() + dataAt, dataSize))
            {
                chunk.resize(start);
                break;
            }
            at += keySize + pad + dataSize;
            seen(head, chunk.data() + keyAt, size_t(keySize));
            inChunk++;
            out.objects++;
        }
        flush();
        out.whole = i == count;
        return out;
    }

    // ---- the cache as a main file and its deltas -------------------------
    //
    // NVK answers every creation with success, found or compiled, so the
    // closed files of the phones' budget cannot be asked first (pipeline.cpp,
    // CreateGraphicsPipeline), and one file written whole is all of the
    // cache there is to write: 341 MB, 8.3 s of the close's 10 on 14 Dec 2026
    // for 391 KB of growth, and 307 of its 342 MB when the 10 s were gone the
    // next time, a card that gave 31 MB a second instead of 41. A session
    // adds a few hundred KB to a cache that old.
    //
    // So once the main file is large (kDeltaMainBytes) a write is only of
    // what no file holds yet: the objects of the driver's blob that neither
    // the main file nor a delta written before has, by their keys, as a blob
    // of their own beside the main file (`<file>.delta`, then
    // `<file>.delta.1`, `.2`, ...), in play and at the close, whatever they
    // come to (WhatToWrite). A start loads them all into one cache. The keys
    // are what tells the objects apart: the driver finds an object of its
    // cache by its type and key, and two blobs that hold the same ones hold
    // the same cache. The real cache of that console is 68,400 objects, all
    // of one type, with keys of 32 bytes.
    //
    // One delta that held all the main file lacked, written again at every
    // write, was tried first (15 Dec 2026). It is as good where a session
    // adds little, 692 KB in 78 ms at the close of that 341 MB cache. On a
    // new cache it is the whole cache over and over: three maps from nothing
    // wrote it as 18, 38, 62 and 63 MB, the last two at the close, which
    // waited 4.1 s for the one under way and took 1.7 s for its own. Each
    // delta of a chain is what was compiled since the last, and the close's
    // is what was compiled since the last write in play.
    //
    // The main file is written whole again by a start, and only by a start:
    // one that finds the deltas grown to ConsolidateAt writes them and the
    // main file as one file before the game goes on, and the deltas go
    // (WholeAtStart). The heap is empty then, there is no level whose reads
    // from the card the write would hold up, and no 10 s it has to be done
    // in. A close that had the main file to write once the deltas were large
    // would be the same 341 MB against the same 10 s, and one given up would
    // have written nothing of its session; in play the copy of a cache that
    // size stays in the heap for as long as the card takes it, through a
    // level's load. A start that finds more than kDeltaFilesKept of them,
    // small as they are, writes them as one delta (DeltasAsOne), and a run
    // that has written kDeltaFilesMost has its next write do the same.
    constexpr uint64_t kDeltaMainBytes = 16u << 20;
    constexpr uint64_t kDeltaMinBytes = 16u << 20;
    // The deltas' size together from which a start writes the main file
    // whole again and they go: an eighth of the main file, 16 MB at the
    // least.
    constexpr uint64_t ConsolidateAt(uint64_t mainBytes)
    {
        return mainBytes / 8 > kDeltaMinBytes ? mainBytes / 8 : kDeltaMinBytes;
    }
    // How many deltas a main file has beside it at the most, `.delta` and
    // `.delta.1` to `.delta.31`: a session writes one at a menu every two
    // minutes at the most and one as it closes. And how many a start leaves
    // as they are.
    constexpr uint32_t kDeltaFilesMost = 32;
    constexpr uint32_t kDeltaFilesKept = 16;

    // What a write of the cache is, in play or as the run ends.
    enum class Write
    {
        Whole,     // the main file: every object of the cache
        Delta,     // beside the main file, the objects no file holds
        Nothing,   // the files hold every object
    };

    // `deltas`: the cache is kept as a main file and deltas (the Switch's,
    // unless MW2_PIPELINE_CACHE_DELTA=0). `mainBytes`: what the main file
    // holds, 0 where there is none. `walked`: the copy of the driver's blob
    // was read to its last object, so that what the files lack of it is
    // known, and `fresh` is how many objects that is. A copy that could not
    // be walked (not laid out as Mesa's blob is known to be) is written
    // whole, as a cache always was.
    constexpr Write WhatToWrite(bool deltas, uint64_t mainBytes, bool walked, uint64_t fresh)
    {
        if (!deltas || mainBytes < kDeltaMainBytes || !walked) return Write::Whole;
        return fresh ? Write::Delta : Write::Nothing;
    }

    // Which file a delta goes to, `next` being one past the last there is:
    // the next of the chain, holding what no file has; or, the chain being
    // full, the first again, holding all the main file lacks, the others
    // removed once it is in place.
    constexpr bool DeltaJoinsChain(uint32_t next) { return next < kDeltaFilesMost; }

    // Whether a start that loaded deltas of `deltaBytes` together beside a
    // main file of `mainBytes` writes them all as one main file.
    // `askedBytes`: MW2_PIPELINE_CACHE_DELTA_KB, another size than
    // ConsolidateAt's; 0 where it is not set. With no deltas kept
    // (MW2_PIPELINE_CACHE_DELTA=0) what an earlier run left goes into the
    // main file at once.
    constexpr bool WholeAtStart(bool deltas, uint64_t mainBytes, uint64_t deltaBytes, uint64_t askedBytes = 0)
    {
        if (!deltaBytes) return false;
        if (!deltas) return true;
        return deltaBytes >= (askedBytes ? askedBytes : ConsolidateAt(mainBytes));
    }

    // Whether a start that loaded `files` deltas and leaves the main file as
    // it is (WholeAtStart) writes them as one delta: more of them than a
    // start should have to open, each a few hundred KB of an old cache's
    // sessions.
    constexpr bool DeltasAsOne(uint32_t files) { return files > kDeltaFilesKept; }

    // An object in a blob, by its type and key (FNV-1a over `head`'s first
    // four bytes and the key). A hash, not the key: 8 bytes an object, and
    // two objects that share one are taken for one, which costs the second a
    // compile at the next start, not a wrong answer.
    inline uint64_t ObjectKeyHash(const uint8_t* head, const uint8_t* key, size_t keySize)
    {
        uint64_t hash = 1469598103934665603ull;
        for (size_t i = 0; i < 4; i++) hash = (hash ^ head[i]) * 1099511628211ull;
        for (size_t i = 0; i < keySize; i++) hash = (hash ^ key[i]) * 1099511628211ull;
        return hash;
    }

    // The objects a file holds, by ObjectKeyHash: added while it is read,
    // sealed, and then asked.
    class KeySet
    {
    public:
        void Add(uint64_t hash) { m_hashes.push_back(hash); }
        void Seal()
        {
            std::sort(m_hashes.begin(), m_hashes.end());
            m_hashes.erase(std::unique(m_hashes.begin(), m_hashes.end()), m_hashes.end());
            m_hashes.shrink_to_fit();
        }
        bool Has(uint64_t hash) const { return std::binary_search(m_hashes.begin(), m_hashes.end(), hash); }
        size_t Size() const { return m_hashes.size(); }
        void Clear() { std::vector<uint64_t>().swap(m_hashes); }
        // How many of these neither `other` nor `also` has got (all sealed):
        // none where every object of this file is in those.
        size_t NotIn(const KeySet& other, const KeySet* also = nullptr) const
        {
            size_t missing = 0;
            for (const uint64_t hash : m_hashes) missing += other.Has(hash) || (also && also->Has(hash)) ? 0 : 1;
            return missing;
        }
        // `other`'s as well (sealed again): the objects of a file and of the
        // one written after it.
        void Join(const KeySet& other)
        {
            m_hashes.insert(m_hashes.end(), other.m_hashes.begin(), other.m_hashes.end());
            Seal();
        }

    private:
        std::vector<uint64_t> m_hashes;
    };

    // The objects of a Mesa blob held whole in memory, in order, each to
    // `visit(head, key, keySize, data, dataSize)`; `head` is the object's
    // 12 bytes (type, key size, data size). False where the blob ends inside
    // an object or names one past its end: the objects before it were
    // visited.
    template <class Visit>
    bool WalkMesaBlob(const uint8_t* blob, size_t size, Visit&& visit)
    {
        constexpr size_t kPrefix = kDriverHeaderBytes + kMesaCountBytes;
        if (size < kPrefix) return false;
        uint32_t count = 0;
        std::memcpy(&count, blob + kDriverHeaderBytes, kMesaCountBytes);
        const auto padTo = [](size_t at, size_t align) { return (align - at % align) % align; };
        size_t at = kPrefix;
        for (uint32_t i = 0; i < count; i++)
        {
            const size_t headPad = padTo(at, kMesaWordAlign);
            if (size - at < headPad + kMesaObjectHeadBytes) return false;
            const uint8_t* head = blob + at + headPad;
            at += headPad + kMesaObjectHeadBytes;
            uint32_t keySize = 0, dataSize = 0;
            std::memcpy(&keySize, head + 4, 4);
            std::memcpy(&dataSize, head + 8, 4);
            if (keySize > size - at) return false;
            const size_t pad = padTo(at + keySize, kMesaAlign);
            if (pad > size - at - keySize || dataSize > size - at - keySize - pad) return false;
            visit(head, blob + at, size_t(keySize), blob + at + keySize + pad, size_t(dataSize));
            at += keySize + pad + dataSize;
        }
        return true;
    }

    // The hash of every object of a blob, sealed; `whole`: all of them were
    // read.
    inline KeySet KeysOf(const uint8_t* blob, size_t size, bool* whole = nullptr)
    {
        KeySet keys;
        const bool all = WalkMesaBlob(blob, size, [&](const uint8_t* head, const uint8_t* key, size_t keySize,
                                                      const uint8_t*, size_t) {
            keys.Add(ObjectKeyHash(head, key, keySize));
        });
        keys.Seal();
        if (whole) *whole = all;
        return keys;
    }

    // Where the objects of a delta go in it: the same header and count as the
    // blob they come from, then each at the offsets a Mesa blob has them
    // (words at a multiple of 4, data at a multiple of 8, from its start).
    class DeltaLayout
    {
    public:
        // Where the next object of these sizes goes; the blob's size after it.
        void Place(size_t keySize, size_t dataSize, size_t& headAt, size_t& keyAt, size_t& dataAt)
        {
            headAt = m_at + (kMesaWordAlign - m_at % kMesaWordAlign) % kMesaWordAlign;
            keyAt = headAt + kMesaObjectHeadBytes;
            dataAt = keyAt + keySize + (kMesaAlign - (keyAt + keySize) % kMesaAlign) % kMesaAlign;
            m_at = dataAt + dataSize;
        }
        size_t Size() const { return m_at; }

    private:
        size_t m_at = kDriverHeaderBytes + kMesaCountBytes;
    };

    struct NewObjects
    {
        uint64_t objects = 0;   // in the blob read
        uint64_t fresh = 0;     // of them not in `known`
        size_t bytes = 0;       // what the fresh ones come to as a blob of their own; 0 where there are none
        bool whole = false;     // the blob read was walked to its last object
    };

    // The objects of a blob that neither `known` nor `also` has got (the
    // main file's, and the deltas' written before), and what they come to as
    // a blob of their own (WriteNew).
    inline NewObjects MeasureNew(const uint8_t* blob, size_t size, const KeySet& known, const KeySet* also = nullptr)
    {
        NewObjects out;
        DeltaLayout layout;
        out.whole = WalkMesaBlob(blob, size, [&](const uint8_t* head, const uint8_t* key, size_t keySize, const uint8_t*,
                                                 size_t dataSize) {
            out.objects++;
            const uint64_t hash = ObjectKeyHash(head, key, keySize);
            if (known.Has(hash) || (also && also->Has(hash))) return;
            size_t headAt, keyAt, dataAt;
            layout.Place(keySize, dataSize, headAt, keyAt, dataAt);
            out.fresh++;
        });
        out.bytes = out.fresh ? layout.Size() : 0;
        return out;
    }

    // That blob, into `to` of `bytes` bytes (what MeasureNew said): the
    // driver's header, the count of the fresh objects, and the objects as
    // they were, laid out for where they now are. False where there is
    // nothing fresh or the bytes are not what the objects come to.
    inline bool WriteNew(const uint8_t* blob, size_t size, const KeySet& known, uint8_t* to, size_t bytes,
                         const KeySet* also = nullptr)
    {
        constexpr size_t kPrefix = kDriverHeaderBytes + kMesaCountBytes;
        if (size < kPrefix || bytes < kPrefix) return false;
        std::memcpy(to, blob, kPrefix);
        DeltaLayout layout;
        uint32_t fresh = 0;
        bool fits = true;
        const bool whole = WalkMesaBlob(blob, size, [&](const uint8_t* head, const uint8_t* key, size_t keySize,
                                                        const uint8_t* data, size_t dataSize) {
            if (!fits) return;
            const uint64_t hash = ObjectKeyHash(head, key, keySize);
            if (known.Has(hash) || (also && also->Has(hash))) return;
            const size_t start = layout.Size();
            size_t headAt, keyAt, dataAt;
            layout.Place(keySize, dataSize, headAt, keyAt, dataAt);
            if (dataAt + dataSize > bytes)
            {
                fits = false;
                return;
            }
            std::memset(to + start, 0, headAt - start);
            std::memcpy(to + headAt, head, kMesaObjectHeadBytes);
            std::memcpy(to + keyAt, key, keySize);
            std::memset(to + keyAt + keySize, 0, dataAt - keyAt - keySize);
            std::memcpy(to + dataAt, data, dataSize);
            fresh++;
        });
        if (!whole || !fits || !fresh || layout.Size() != bytes) return false;
        std::memcpy(to + kDriverHeaderBytes, &fresh, kMesaCountBytes);
        return true;
    }

    // The copy the cache is written from. The driver is asked how large its
    // cache is and then for the bytes, and between the two answers another
    // thread's creation can add to it: the threads that compile hold the
    // caches' lock as the save does, shared (pipeline.cpp, CreationLock; one
    // at a time only on the phones' drivers), and one that waited for the
    // driver's own lock while the cache was measured is let in as the
    // measuring ends. The bytes then no longer fit, and the driver says so
    // (VK_INCOMPLETE) having written the objects that did: a cache as good as
    // any, short of the last few. That answer was taken for a failure and the
    // save dropped without a word. The Switch's close from the HOME menu is
    // where it happens: the shader workers and the optimiser are told to stop
    // and left to finish the pipeline they are in (renderer_libraries.cpp,
    // LeavePreparing), which takes them up to 1.7 s, and the cache is
    // measured and copied in that time. Six closes of 3 and 4 Dec 2026 wrote
    // nothing that way, among them the one after thirteen maps in one launch,
    // whose last 911 s of compiling (15 MB) were never written.
    //
    // So the copy has room for what is added meanwhile, a sixty-fourth of the
    // cache and a megabyte more (a pipeline is some 10 KB of it), and a copy
    // that is short all the same is written as what it is.
    constexpr size_t CopyRoom(size_t measured) { return measured + measured / 64 + (size_t(1) << 20); }

    enum class Copy
    {
        Whole,   // every object the cache held as it was copied
        Short,   // the objects that fit: a cache, less the ones made meanwhile
        None,    // nothing of use
    };

    // What the driver's answer to the copy is: `success` VK_SUCCESS,
    // `incomplete` VK_INCOMPLETE, `got` the bytes it wrote.
    constexpr Copy CopyTaken(bool success, bool incomplete, size_t got)
    {
        if (got < kDriverHeaderBytes) return Copy::None;
        return success ? Copy::Whole : incomplete ? Copy::Short : Copy::None;
    }

    // What is read back of a file just written, before it takes the place
    // of the one it was written for (pipeline.cpp, WrittenAsMeant): every
    // byte of a file of `kReadBackWhole` or less, which is what a session
    // adds to a cache that has been played with (498,518 bytes on 14 Dec
    // 2026), and of a larger one `kReadBackPieces` pieces of
    // `kReadBackPiece`, the first at its start, the last at its end and the
    // others evenly between: a megabyte in all, on a phone that saves every
    // few seconds as on the Switch, where the 341 MB of a main file read
    // back whole would be ten seconds of the card. `Pieces()` of them, the
    // `i`th `Count(i)` bytes at `At(i)`.
    constexpr size_t kReadBackPiece = size_t(64) << 10;
    constexpr size_t kReadBackWhole = size_t(1) << 20;
    constexpr size_t kReadBackPieces = 16;
    struct ReadBack
    {
        size_t bytes = 0;

        constexpr bool Whole() const { return bytes <= kReadBackWhole; }
        constexpr size_t Pieces() const
        {
            return Whole() ? (bytes + kReadBackPiece - 1) / kReadBackPiece : kReadBackPieces;
        }
        constexpr size_t At(size_t i) const
        {
            return Whole() ? i * kReadBackPiece
                           : size_t(uint64_t(bytes - kReadBackPiece) * i / (kReadBackPieces - 1));
        }
        constexpr size_t Count(size_t i) const
        {
            return bytes - At(i) < kReadBackPiece ? bytes - At(i) : kReadBackPiece;
        }
    };

    // The Switch's close from the HOME menu. The system ends the process 15
    // seconds after it asked, and a write still under way then takes the end
    // reports and the clean exit with it: the HOME menu reports an error. So
    // the cache's write has the first 10 of them and no more
    // (MW2_PIPELINE_CACHE_CLOSE_MS), which leaves the piece of it that is at
    // the card as they end (cache_file.h: 4 MB, 1.3 s at the slowest the
    // card has been), the end reports, exit.txt and the exit itself their
    // time twice over.
    //
    // A write is begun whenever there is time left, whatever the cache's
    // size: it is given up at its next piece once the time is gone
    // (WriteGoesOn), its `.partial` is removed and the file is as it was, and
    // what is not written is what was compiled since the file last was,
    // which the next start builds again from the list in shaders.bin. It was
    // begun only if it should be done by then, counted at 32 MB a second,
    // which refused every cache over 319 MB: a player's console had one of
    // 325 MB on 14 Dec 2026, never written again, and a start that built all
    // that the one before had built. The card writes 52 to 60 MB a second at
    // a close (2.0 s for 105 MB and 3.1 s for 178 MB on 2 Dec, 5.85 s for
    // 341 MB on 14 Dec), 20 once with a level's reads under it (5.9 s for 119
    // MB, 4 Dec): a cache of 341 MB is written in the time it has unless the
    // card is at 34 MB a second or less, and then it is the time that is
    // lost, not the file. That is the close of a cache kept in one file
    // (MW2_PIPELINE_CACHE_DELTA=0, or one not yet kDeltaMainBytes); from
    // there on the close's write is the delta, which is small.
    constexpr uint64_t kCloseAllowedMs = 15000;
    constexpr uint64_t kCloseWriteMs = 10000;
    constexpr bool WriteGoesOn(uint64_t elapsedMs, uint64_t writeMs = kCloseWriteMs) { return elapsedMs < writeMs; }

    // ---- the write while the game is played -------------------------------
    //
    // The cache is written while the game is played so that the close has
    // little left to write, or nothing, and a run that ends any other way,
    // a console that sleeps or a crash, has lost a level's compiles at most.
    // The driver gives its cache only into one block as large as itself,
    // which has to be copied whole before what is new in it can be told
    // (MeasureNew), and the Switch's heap a few levels in has no such block
    // for a cache that has grown for weeks (the census at the end of a level
    // on a lever build: malloc's largest free piece 0.3 MB, the zone's 24 MB,
    // 119 MB between them, for a cache of 341 MB). That one is the close's,
    // which gives the frame arena back for the copy, and is a delta of a few
    // hundred KB. A cache that is smaller is written when this says so.
    //
    // When: at a safe point, no level loading or drawn (`safePointsOnly`:
    // the menus, the lobby, a scoreboard, where a hitch of the card or of
    // the driver's lock is nobody's frame), once the file lacks
    // `growthBytes` of the cache, `everyMs` after the last write; in a level
    // only when `burstBytes` are unwritten, as they are in a first run,
    // which compiles all the time. The Switch's own: 1 MB, 120 s, 48 MB.
    // Written in a level, however it was paced, the cache held the title's
    // own reads from the card up: in the 193 s of a cold start's seven
    // writes the title stood still five times for 115 to 801 ms between
    // world frames with the renderer's thread idle, and not once in the
    // 257 s outside them (cps5).
    //
    // `quietMs`, a wait for the compiling to be over (no creation that took
    // 2 ms or more for that long), is 0 on the Switch. It was 3 s, and a
    // first run never had them: its workers compile through every lobby and
    // scoreboard, so nothing at all was written before the 48 MB, 616 s into
    // the run (cpc1), and a run that ended before then had compiled for
    // nothing. And the growth was 8 MB while every write was the whole file
    // (a match on a map played before adds 400 KB to 140 MB, and writing all
    // of it made frames of 60 to 130 ms while a level streamed); a write is
    // now what the main file lacks. The phones write as soon as there is
    // anything (growth 0, no wait, no quiet, any time), as they always did.
    struct PlayWrite
    {
        uint64_t growthBytes = 0;
        uint64_t everyMs = 0;
        uint64_t quietMs = 0;
        uint64_t burstBytes = 0;   // 0: no burst
        bool safePointsOnly = false;
    };
    constexpr PlayWrite kSwitchPlayWrite{ 1u << 20, 120000, 0, 48u << 20, true };
    // `inLevel`: a level is loading or its world is drawn, not a menu.
    constexpr bool PlayWriteDue(const PlayWrite& rule, uint64_t unsavedBytes, uint64_t sinceWriteMs,
                                uint64_t sinceCompileMs, bool inLevel = false)
    {
        if (unsavedBytes < rule.growthBytes || sinceWriteMs < rule.everyMs) return false;
        if (rule.safePointsOnly && inLevel) return rule.burstBytes && unsavedBytes >= rule.burstBytes;
        return sinceCompileMs >= rule.quietMs || (rule.burstBytes && unsavedBytes >= rule.burstBytes);
    }

    // The copy a write in play is made from is as large as the cache, and a
    // level's load may begin while it is there. So it is made only where the
    // heap keeps `kPlayHeadroomBytes` free beside it (a seven-map session's
    // least in play was 206 MB, 97 MB for a moment in a load of eighteen):
    // `heapFreeBytes` is all that malloc and the zone of large pieces can
    // still give. Where it is not made the write waits, asked again no
    // oftener than `everyMs` (it was asked every 10 s, 160 times in a session
    // of eighteen loads, each a line of the log), and the close writes it.
    constexpr uint64_t kPlayHeadroomBytes = 128u << 20;
    constexpr bool RoomInPlay(uint64_t heapFreeBytes, uint64_t copyBytes)
    {
        return heapFreeBytes >= copyBytes && heapFreeBytes - copyBytes >= kPlayHeadroomBytes;
    }

    // The write itself is paced while a level is played: the game's own
    // reads from the card wait for a write that holds it (the whole 140 MB
    // cache written in one go, 3.6 s, made frames of 60 to 130 ms), so it is
    // made of pieces of 512 KB, 10 ms of the card each at 50 MB a second,
    // with `kPlayPauseMs` between them for the reads to go through. One begun
    // in a menu goes at the card's speed until a level is played. The
    // close's is not paced: it has seconds, not minutes.
    constexpr uint64_t kPlayPieceBytes = 512u << 10;
    constexpr uint64_t kPlayPauseMs = 25;

    // A write in play that failed -- a card with no room, a card that takes
    // nothing -- is not asked again by the saver's next call, 10 s on: each
    // ask copies the whole cache and writes until the card refuses. After
    // the `failures`th in a row the next waits this long: 10 s, then twice
    // the last, 10 minutes at most; after `kFailedWritesMost` in a row no
    // more is tried in this run (`kNoMoreWrites`). A write that is done
    // starts the count again, and the close's is tried whatever came before:
    // it is one write, and the last chance.
    constexpr uint64_t kFailedWriteWaitMs = 10000;
    constexpr uint64_t kFailedWriteWaitMostMs = 600000;
    constexpr int kFailedWritesMost = 8;
    constexpr uint64_t kNoMoreWrites = ~uint64_t(0);
    constexpr uint64_t FailedWriteWaitMs(int failures)
    {
        if (failures <= 0) return 0;
        if (failures >= kFailedWritesMost) return kNoMoreWrites;
        uint64_t wait = kFailedWriteWaitMs;
        for (int n = 1; n < failures && wait < kFailedWriteWaitMostMs; ++n) wait *= 2;
        return wait < kFailedWriteWaitMostMs ? wait : kFailedWriteWaitMostMs;
    }
    // Whether a write in play may be tried `sinceFailedMs` after the last of
    // `failures` in a row.
    constexpr bool WriteAfterFailures(int failures, uint64_t sinceFailedMs)
    {
        const uint64_t wait = FailedWriteWaitMs(failures);
        return wait != kNoMoreWrites && sinceFailedMs >= wait;
    }
}
