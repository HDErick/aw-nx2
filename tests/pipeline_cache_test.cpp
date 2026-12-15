// Whether the driver's pipeline cache is kept between runs and whether a blob
// read back may reach the driver (runtime/gpu/vulkan/pipeline_cache_rules.h),
// with no device: no Mali phone is here, so the rule is held to the driver
// versions the reporting phones show (a Galaxy A35: Mali-G68, r38p1, 38.1.0).
//
//   * Every GPU but a Mali keeps it, whatever MW2_PERSIST_PIPELINE_CACHE says.
//   * A Mali keeps it from r38 on and not before; 1 keeps it under any
//     release, 0 under none, and anything else set counts as 1 (env::Flag).
//   * A blob whose driver header (VkPipelineCacheHeaderVersionOne) is short,
//     gives a size it cannot have, is not version one, or names another
//     vendor, device or pipelineCacheUUID is set aside before the driver sees
//     it; one that names this device is not.
//   * A Mesa blob streamed in pieces (StreamMesaBlob) gives pieces that each
//     load as Mesa loads a blob, holding every object as it was; a blob cut
//     short or naming a size past its end gives the objects before that.
//   * The copy the cache is written from has room for what another thread
//     compiles between the cache's being measured and its being copied, and
//     a copy the driver calls incomplete is a cache and is written (CopyRoom,
//     CopyTaken): taken for a failure, it was a save dropped without a word.
//   * At the Switch's close from the HOME menu the cache's write has the
//     first 10 of the system's 15 s (WriteGoesOn): a write is begun
//     whatever the cache's size, and one that is begun is given up at its
//     next piece when the time is gone. While the game is played the cache
//     is written when PlayWriteDue says so: between levels, and in a level
//     only when 48 MB of it are unwritten.
//   * The file is replaced so that a run ending at any point of the write
//     leaves a whole cache for the next start: the one that was there, or
//     the new one (runtime/gpu/vulkan/cache_file.h). Held here to files in
//     memory that end the run at each of the write's operations in turn and
//     the two starts after it at each of theirs -- a write that is cut off
//     having left the file its whole length and not its bytes, so that a
//     file a run was still writing is never taken for a cache -- on a file
//     system that renames over a file and on one that will not (Horizon's),
//     with every step failing, with the write given up before each piece,
//     and with whatever an earlier run can have left beside the cache; and
//     to the real files of this machine, with both kinds of rename.
#include "gpu/vulkan/cache_file.h"
#include "gpu/vulkan/pipeline_cache_rules.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace
{
    namespace rules = vk::pipeline::cache_rules;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    // VK_MAKE_VERSION, as a Mali's driverVersion is made.
    constexpr uint32_t Version(uint32_t release, uint32_t patch) { return (release << 22) | (patch << 12); }

    constexpr uint32_t kVendor = 0x13B5, kDevice = 0x92041010;   // the Galaxy A35's Mali-G68
    const uint8_t kUuid[16] = { 0x16, 0x4F, 0xE9, 0xDB, 0x6E, 0xFE, 0x7B, 0x8B,
                                0x7B, 0x93, 0x95, 0x04, 0x5D, 0x54, 0xEE, 0x21 };

    void Put(std::vector<uint8_t>& blob, size_t at, uint32_t value) { std::memcpy(blob.data() + at, &value, 4); }

    // A blob as the driver writes it: its header, then `payload` bytes.
    std::vector<uint8_t> Blob(size_t payload = 64)
    {
        std::vector<uint8_t> blob(rules::kDriverHeaderBytes + payload, 0xAB);
        Put(blob, 0, uint32_t(rules::kDriverHeaderBytes));
        Put(blob, 4, rules::kHeaderVersionOne);
        Put(blob, 8, kVendor);
        Put(blob, 12, kDevice);
        std::memcpy(blob.data() + 16, kUuid, sizeof kUuid);
        return blob;
    }

    bool Accepted(const std::vector<uint8_t>& blob)
    {
        return rules::DriverHeaderProblem(blob.data(), blob.size(), kVendor, kDevice, kUuid) == nullptr;
    }

    void KeepRule()
    {
        // Not a Mali: always, and the switch is not read.
        for (const char* asked : { (const char*)nullptr, "0", "1" })
            Check(rules::KeepAcrossRuns(false, Version(1, 0), asked).keep,
                  std::string("a GPU that is not a Mali keeps its cache with the switch ") + (asked ? asked : "unset"));

        // A Mali, unasked, by its release.
        Check(rules::MaliRelease(Version(38, 1)) == 38, "38.1.0 is r38");
        Check(rules::MaliRelease(Version(54, 1)) == 54, "54.1.0 is r54");
        const struct { uint32_t release, patch; bool kept; } releases[] = {
            { 26, 0, false }, { 26, 2, false }, { 32, 1, false }, { 37, 9, false },
            { 38, 0, true }, { 38, 1, true }, { 49, 1, true }, { 54, 1, true }, { 56, 0, true },
        };
        for (const auto& r : releases)
        {
            const rules::Keep keep = rules::KeepAcrossRuns(true, Version(r.release, r.patch), nullptr);
            Check(keep.keep == r.kept, "a Mali under r" + std::to_string(r.release) + "p" + std::to_string(r.patch) +
                                           (r.kept ? " keeps" : " does not keep") + " its cache unasked");
            Check(keep.why && keep.why[0], "the decision says why");
        }

        // The switch, either way.
        Check(rules::KeepAcrossRuns(true, Version(32, 1), "1").keep, "MW2_PERSIST_PIPELINE_CACHE=1 keeps it under r32");
        Check(rules::KeepAcrossRuns(true, Version(26, 0), "yes").keep, "any value but 0 counts as 1, as env::Flag reads it");
        Check(!rules::KeepAcrossRuns(true, Version(38, 1), "0").keep, "MW2_PERSIST_PIPELINE_CACHE=0 refuses it under r38");
        Check(!rules::KeepAcrossRuns(true, Version(54, 1), "0").keep, "MW2_PERSIST_PIPELINE_CACHE=0 refuses it under r54");
        Check(rules::KeepAcrossRuns(true, Version(38, 1), "00").keep, "only a lone 0 refuses it");
    }

    void DriverHeader()
    {
        Check(Accepted(Blob()), "this device's blob reaches the driver");
        Check(Accepted(Blob(0)), "a blob of its header alone reaches the driver");

        Check(rules::DriverHeaderProblem(nullptr, 0, kVendor, kDevice, kUuid) != nullptr, "no blob is set aside");
        std::vector<uint8_t> blob = Blob();
        Check(rules::DriverHeaderProblem(blob.data(), rules::kDriverHeaderBytes - 1, kVendor, kDevice, kUuid) != nullptr,
              "a blob shorter than the driver's header is set aside");

        blob = Blob();
        Put(blob, 0, 16);
        Check(!Accepted(blob), "a header size under 32 is set aside");
        blob = Blob(8);
        Put(blob, 0, uint32_t(blob.size() + 1));
        Check(!Accepted(blob), "a header size past the blob's end is set aside");
        blob = Blob(8);
        Put(blob, 0, uint32_t(blob.size()));
        Check(Accepted(blob), "a longer header that fits is taken");
        blob = Blob();
        Put(blob, 0, 0);
        Check(!Accepted(blob), "a zero-filled header is set aside");
        Check(!Accepted(std::vector<uint8_t>(4096, 0)), "a zero-filled file is set aside");

        blob = Blob();
        Put(blob, 4, 2);
        Check(!Accepted(blob), "a header that is not version one is set aside");
        blob = Blob();
        Put(blob, 8, 0x5143);
        Check(!Accepted(blob), "another vendor's blob is set aside");
        blob = Blob();
        Put(blob, 12, 0x92020010);
        Check(!Accepted(blob), "another device's blob is set aside");
        for (size_t at = 16; at < 32; at++)
        {
            blob = Blob();
            blob[at] ^= 1;
            Check(!Accepted(blob), "a blob whose UUID differs at byte " + std::to_string(at) + " is set aside");
        }
    }

    // One of Mesa's cache objects (vk_pipeline_cache.c).
    struct Object
    {
        int32_t type = 0;
        std::vector<uint8_t> key, data;
        bool operator==(const Object&) const = default;
    };

    void Append(std::vector<uint8_t>& blob, const void* bytes, size_t size)
    {
        const uint8_t* from = static_cast<const uint8_t*>(bytes);
        blob.insert(blob.end(), from, from + size);
    }

    // As vk_common_GetPipelineCacheData writes them (src/util/blob.c): the
    // header, the count, then each object, its three words at a multiple of 4
    // (blob_write_uint32 aligns) and its data at a multiple of 8 from the
    // blob's start. `heads`: where each object's words are.
    std::vector<uint8_t> MesaBlob(const std::vector<Object>& objects, std::vector<size_t>* heads = nullptr)
    {
        std::vector<uint8_t> blob = Blob(0);
        const uint32_t count = uint32_t(objects.size());
        Append(blob, &count, 4);
        for (const Object& object : objects)
        {
            blob.resize((blob.size() + 3) & ~size_t(3), 0);
            if (heads) heads->push_back(blob.size());
            const uint32_t words[3] = { uint32_t(object.type), uint32_t(object.key.size()),
                                        uint32_t(object.data.size()) };
            Append(blob, words, sizeof words);
            Append(blob, object.key.data(), object.key.size());
            blob.resize((blob.size() + 7) & ~size_t(7), 0);
            Append(blob, object.data.data(), object.data.size());
        }
        return blob;
    }

    // As vk_pipeline_cache_load reads one (blob_read_uint32 aligns to 4):
    // false where the header differs from this device's or the blob is
    // overrun.
    bool MesaLoad(const uint8_t* blob, size_t size, std::vector<Object>& out)
    {
        if (size < 36 || std::memcmp(blob, Blob(0).data(), 32) != 0) return false;
        uint32_t count = 0;
        std::memcpy(&count, blob + 32, 4);
        size_t at = 36;
        for (uint32_t i = 0; i < count; i++)
        {
            at = (at + 3) & ~size_t(3);
            if (at > size || size - at < 12) return false;
            uint32_t words[3];
            std::memcpy(words, blob + at, 12);
            at += 12;
            Object object;
            object.type = int32_t(words[0]);
            if (size - at < words[1]) return false;
            object.key.assign(blob + at, blob + at + words[1]);
            at = (at + words[1] + 7) & ~size_t(7);
            if (at > size || size - at < words[2]) return false;
            object.data.assign(blob + at, blob + at + words[2]);
            at += words[2];
            out.push_back(std::move(object));
        }
        return at == size;
    }

    struct Stream
    {
        rules::Streamed streamed;
        std::vector<Object> loaded;
        size_t largest = 0;
        bool piecesLoad = true;
    };

    // `blob` streamed in pieces of about `chunkBytes`, each loaded as Mesa
    // would; `size` is what the file says the blob is.
    Stream StreamOf(const std::vector<uint8_t>& blob, size_t chunkBytes, size_t size)
    {
        Stream out;
        size_t at = 0;
        out.streamed = rules::StreamMesaBlob(
            size, chunkBytes,
            [&](void* to, size_t n) {
                if (n > blob.size() - at) return false;
                if (n) std::memcpy(to, blob.data() + at, n);
                at += n;
                return true;
            },
            [&](const uint8_t* piece, size_t pieceSize) {
                out.largest = std::max(out.largest, pieceSize);
                out.piecesLoad = MesaLoad(piece, pieceSize, out.loaded) && out.piecesLoad;
            });
        return out;
    }

    void MesaStream()
    {
        // Keys and data of every length up to past the alignment, some empty,
        // and one object larger than a piece.
        std::vector<Object> objects;
        for (uint32_t i = 0; i < 40; i++)
        {
            Object object;
            object.type = int32_t(i % 3) - 1;
            object.key.assign(i % 23, uint8_t(i));
            object.data.assign((i * 37) % 101, uint8_t(0x80 | i));
            objects.push_back(object);
        }
        objects[17].data.assign(5000, 0x5A);
        std::vector<size_t> heads;
        const std::vector<uint8_t> blob = MesaBlob(objects, &heads);
        std::vector<Object> whole;
        Check(MesaLoad(blob.data(), blob.size(), whole) && whole == objects, "the test's blob loads as written");
        size_t padded = 0, offEight = 0;
        for (size_t i = 1; i < heads.size(); i++)
        {
            padded += (objects[i - 1].data.size() % 4) != 0;
            offEight += heads[i] % 8 != 0;
        }
        Check(padded > 5 && offEight > 5, "the test's objects have zeros before their words and words off a multiple of 8");

        for (const size_t chunkBytes : { size_t(1), size_t(256), size_t(1000), size_t(4) << 20 })
        {
            const Stream s = StreamOf(blob, chunkBytes, blob.size());
            const std::string in = " (pieces of " + std::to_string(chunkBytes) + " bytes)";
            Check(s.streamed.whole, "the whole blob is read" + in);
            Check(s.piecesLoad, "every piece loads as a blob of its own" + in);
            Check(s.loaded == objects, "the pieces hold every object, in order, as it was" + in);
            Check(s.streamed.objects == objects.size(), "every object is counted" + in);
            if (chunkBytes >= blob.size()) Check(s.streamed.chunks == 1, "a blob under a piece is one piece" + in);
            if (chunkBytes == 256)
                Check(s.largest < 256 || s.largest >= 5000, "a piece outgrows its size only for an object larger" + in);
        }

        // Cut inside the last object: the ones before it are taken.
        std::vector<uint8_t> cut(blob.begin(), blob.end() - 1);
        Stream s = StreamOf(cut, 256, cut.size());
        Check(!s.streamed.whole && s.loaded.size() == objects.size() - 1 && s.piecesLoad,
              "a blob cut inside its last object gives the objects before it");
        // A file that says it is longer than what can be read.
        s = StreamOf(cut, 256, blob.size());
        Check(!s.streamed.whole && s.loaded.size() == objects.size() - 1, "a read that comes up short stops there");

        // A data size past the blob's end is not read or allocated.
        std::vector<size_t> lyingHeads;
        std::vector<uint8_t> lying = MesaBlob({ objects[0], objects[1] }, &lyingHeads);
        Put(lying, lyingHeads[1] + 8, 0xFFFFFFF0u);
        s = StreamOf(lying, 256, lying.size());
        Check(!s.streamed.whole && s.loaded.size() == 1 && s.largest < 256,
              "an object whose data runs past the blob's end stops the read");

        s = StreamOf(MesaBlob({}), 256, MesaBlob({}).size());
        Check(s.streamed.whole && s.streamed.chunks == 0, "a blob of no objects is no pieces");
        s = StreamOf(Blob(0), 256, rules::kDriverHeaderBytes);
        Check(!s.streamed.whole && s.streamed.chunks == 0, "a blob of the header alone is nothing");

        // Through BufferedReader over a source that gives at most `most`
        // bytes a call, with buffers smaller and larger than the objects.
        for (const size_t buffer : { size_t(1), size_t(7), size_t(64), size_t(4096), size_t(1) << 20 })
            for (const size_t most : { size_t(1), size_t(5), size_t(1) << 30 })
            {
                size_t at = 0;
                rules::BufferedReader reader(
                    [&](void* to, size_t n) {
                        const size_t k = std::min({ n, most, blob.size() - at });
                        std::memcpy(to, blob.data() + at, k);
                        at += k;
                        return k;
                    },
                    buffer);
                std::vector<Object> loaded;
                bool piecesLoad = true;
                const rules::Streamed r = rules::StreamMesaBlob(blob.size(), 1000, reader, [&](const uint8_t* p, size_t n) {
                    piecesLoad = MesaLoad(p, n, loaded) && piecesLoad;
                });
                Check(r.whole && piecesLoad && loaded == objects,
                      "buffered reads of " + std::to_string(buffer) + " bytes from a source giving " +
                          std::to_string(most) + " a call give every object");
            }
    }

    // The objects of `blob` that neither `known` nor `also` has got as a blob
    // of their own, as pipeline.cpp makes it: measured, then written into a
    // buffer of that size.
    struct Extracted
    {
        std::vector<uint8_t> blob;
        uint64_t objects = 0, fresh = 0;
        bool whole = false;
    };

    Extracted ExtractNew(const uint8_t* blob, size_t size, const rules::KeySet& known,
                         const rules::KeySet* also = nullptr)
    {
        Extracted out;
        const rules::NewObjects measured = rules::MeasureNew(blob, size, known, also);
        out.objects = measured.objects;
        out.fresh = measured.fresh;
        out.whole = measured.whole;
        if (!measured.bytes) return out;
        out.blob.resize(measured.bytes);
        if (!rules::WriteNew(blob, size, known, out.blob.data(), out.blob.size(), also)) out.blob.clear();
        return out;
    }

    // The cache as a main file and a delta (pipeline_cache_rules.h): the
    // objects of a blob that the main file's keys do not have, as a blob of
    // their own.
    void DeltaRule()
    {
        // 47 objects of every length (some empty, words off a multiple of 8);
        // the main file has the first 40 and a session added the other 7,
        // which the driver's blob has among them, not at the end.
        std::vector<Object> all;
        for (uint32_t i = 0; i < 47; i++)
        {
            Object object;
            object.type = int32_t(i % 3) - 1;
            object.key.assign(1 + i % 23, uint8_t(i));
            object.data.assign((i * 37) % 101, uint8_t(0x80 | i));
            all.push_back(object);
        }
        all[17].data.assign(5000, 0x5A);
        const std::vector<Object> main(all.begin(), all.begin() + 40);
        std::vector<Object> grown = all;
        std::rotate(grown.begin() + 3, grown.begin() + 40, grown.begin() + 41);   // one of the new ones early
        std::rotate(grown.begin() + 20, grown.begin() + 41, grown.begin() + 43);
        std::rotate(grown.begin() + 33, grown.end() - 1, grown.end());            // and one in front of the last
        const std::vector<uint8_t> mainBlob = MesaBlob(main), grownBlob = MesaBlob(grown);

        bool whole = false;
        const rules::KeySet known = rules::KeysOf(mainBlob.data(), mainBlob.size(), &whole);
        Check(whole && known.Size() == 40, "the main file's 40 objects are 40 keys");

        const Extracted delta = ExtractNew(grownBlob.data(), grownBlob.size(), known);
        std::vector<Object> expected;
        for (const Object& object : grown)
            if (std::find(main.begin(), main.end(), object) == main.end()) expected.push_back(object);
        Check(delta.whole && delta.objects == 47 && delta.fresh == 7 && expected.size() == 7,
              "7 of the driver's 47 objects are not in the main file");
        std::vector<Object> loaded;
        Check(MesaLoad(delta.blob.data(), delta.blob.size(), loaded) && loaded == expected,
              "the delta loads as a blob of its own and holds those 7, in the blob's order, as they were");
        Check(std::memcmp(delta.blob.data(), grownBlob.data(), rules::kDriverHeaderBytes) == 0,
              "with the driver's own header");
        const Stream streamed = StreamOf(delta.blob, 256, delta.blob.size());
        Check(streamed.streamed.whole && streamed.loaded == expected, "and streams as the main file does");

        // The main file and the delta are the driver's blob: every object, once.
        std::vector<Object> both = main;
        both.insert(both.end(), loaded.begin(), loaded.end());
        bool every = both.size() == all.size();
        for (const Object& object : all) every = every && std::find(both.begin(), both.end(), object) != both.end();
        Check(every, "the main file's objects and the delta's are all 47");

        // Nothing new, and everything new.
        const Extracted none = ExtractNew(mainBlob.data(), mainBlob.size(), known);
        Check(none.whole && none.objects == 40 && none.fresh == 0 && none.blob.empty(), "no new object is no blob");
        const rules::KeySet empty;
        const Extracted every2 = ExtractNew(grownBlob.data(), grownBlob.size(), empty);
        loaded.clear();
        Check(every2.fresh == 47 && MesaLoad(every2.blob.data(), every2.blob.size(), loaded) && loaded == grown &&
                  every2.blob == grownBlob,
              "with no keys known the delta is the blob, byte for byte");
        // WriteNew writes what was measured and nothing else: not into a buffer of another size, not from a
        // blob that is not the one measured.
        {
            const rules::NewObjects m = rules::MeasureNew(grownBlob.data(), grownBlob.size(), known);
            std::vector<uint8_t> to(m.bytes + 8, 0xCC);
            Check(rules::WriteNew(grownBlob.data(), grownBlob.size(), known, to.data(), m.bytes) &&
                      std::equal(delta.blob.begin(), delta.blob.end(), to.begin()) && to[m.bytes] == 0xCC,
                  "WriteNew gives the bytes MeasureNew counted, and no more");
            Check(!rules::WriteNew(grownBlob.data(), grownBlob.size(), known, to.data(), m.bytes - 1) &&
                      !rules::WriteNew(grownBlob.data(), grownBlob.size(), known, to.data(), m.bytes + 1) &&
                      !rules::WriteNew(mainBlob.data(), mainBlob.size(), known, to.data(), m.bytes),
                  "and refuses a buffer of another size, or no new object");
        }

        // The keys read as the stream reads them: a main file loaded a piece at a time gives the same.
        rules::KeySet seenKeys;
        {
            size_t at = 0;
            const rules::Streamed r = rules::StreamMesaBlob(
                mainBlob.size(), 300,
                [&](void* to, size_t n) {
                    if (n > mainBlob.size() - at) return false;
                    if (n) std::memcpy(to, mainBlob.data() + at, n);
                    at += n;
                    return true;
                },
                [](const uint8_t*, size_t) {},
                [&](const uint8_t* head, const uint8_t* key, size_t keySize) {
                    seenKeys.Add(rules::ObjectKeyHash(head, key, keySize));
                });
            seenKeys.Seal();
            Check(r.whole && seenKeys.Size() == 40, "a stream of the main file tells of its 40 objects");
        }
        bool same = true;
        for (const Object& object : main)
        {
            uint32_t words[3] = { uint32_t(object.type), uint32_t(object.key.size()), uint32_t(object.data.size()) };
            same = same && seenKeys.Has(rules::ObjectKeyHash(reinterpret_cast<const uint8_t*>(words), object.key.data(),
                                                             object.key.size())) &&
                   known.Has(rules::ObjectKeyHash(reinterpret_cast<const uint8_t*>(words), object.key.data(),
                                                  object.key.size()));
        }
        Check(same, "and its keys are the ones the walk of the blob gives");

        // An object is its type and its key: not its data, not its length.
        const uint32_t a[3] = { 1, 4, 10 }, b[3] = { 1, 4, 99 }, c[3] = { 2, 4, 10 };
        const uint8_t key[4] = { 9, 8, 7, 6 };
        Check(rules::ObjectKeyHash(reinterpret_cast<const uint8_t*>(a), key, 4) ==
                  rules::ObjectKeyHash(reinterpret_cast<const uint8_t*>(b), key, 4) &&
                  rules::ObjectKeyHash(reinterpret_cast<const uint8_t*>(a), key, 4) !=
                      rules::ObjectKeyHash(reinterpret_cast<const uint8_t*>(c), key, 4),
              "an object is its type and its key");

        // A blob cut inside an object: the objects before it are still found, and said not to be whole.
        const std::vector<uint8_t> cut(grownBlob.begin(), grownBlob.end() - 1);
        const Extracted cutDelta = ExtractNew(cut.data(), cut.size(), known);
        Check(!cutDelta.whole && cutDelta.objects == 46, "a copy cut inside its last object gives the 46 before it");
        bool cutWhole = true;
        rules::KeysOf(cut.data(), cut.size(), &cutWhole);
        Check(!cutWhole, "and its keys say so");
        Check(!ExtractNew(grownBlob.data(), 20, known).whole && ExtractNew(grownBlob.data(), 20, known).blob.empty(),
              "a copy shorter than the header is nothing");

        // A delta the main file holds every object of -- what a start leaves
        // that wrote the two as one file and ended before the delta was
        // removed -- is told from one it lacks objects of.
        const rules::KeySet deltaKeys = rules::KeysOf(delta.blob.data(), delta.blob.size());
        const rules::KeySet grownKeys = rules::KeysOf(grownBlob.data(), grownBlob.size());
        Check(deltaKeys.Size() == 7 && deltaKeys.NotIn(known) == 7 && grownKeys.NotIn(known) == 7,
              "the delta's 7 objects are not in the main file it was written beside");
        Check(deltaKeys.NotIn(grownKeys) == 0 && known.NotIn(grownKeys) == 0 && rules::KeySet().NotIn(known) == 0,
              "and all of them are in a main file written whole since");

        // What a write is (WhatToWrite): the file whole while it is under
        // 16 MB, with no deltas kept, or from a copy that could not be
        // walked; from there on what the main file lacks, whatever that
        // comes to.
        constexpr uint64_t kMB = 1u << 20;
        using rules::Write;
        Check(rules::WhatToWrite(true, 0, true, 5) == Write::Whole &&
                  rules::WhatToWrite(true, 16 * kMB - 1, true, 5) == Write::Whole,
              "a main file under 16 MB, or none yet, is written whole");
        Check(rules::WhatToWrite(false, 341 * kMB, true, 5) == Write::Whole &&
                  rules::WhatToWrite(false, 341 * kMB, true, 0) == Write::Whole,
              "and so is any with MW2_PIPELINE_CACHE_DELTA=0");
        Check(rules::WhatToWrite(true, 341 * kMB, false, 5) == Write::Whole &&
                  rules::WhatToWrite(true, 341 * kMB, false, 0) == Write::Whole,
              "and one whose copy could not be walked to its last object");
        Check(rules::WhatToWrite(true, 16 * kMB, true, 1) == Write::Delta &&
                  rules::WhatToWrite(true, 341 * kMB, true, 104) == Write::Delta,
              "from 16 MB on a write is what the main file lacks");
        // The close that was given up on 14 Dec 2026 had the main file's
        // 341 MB to write once its delta was large; a delta is a delta now
        // however many objects it is, and the 10 s are never the main file's.
        Check(rules::WhatToWrite(true, 341 * kMB, true, 68400) == Write::Delta,
              "however many objects that is: the main file is not a close's to write again");
        Check(rules::WhatToWrite(true, 341 * kMB, true, 0) == Write::Nothing, "and nothing where it lacks nothing");

        // When the main file is written whole again: by a start that finds
        // the delta grown (WholeAtStart).
        Check(rules::ConsolidateAt(0) == 16 * kMB && rules::ConsolidateAt(100 * kMB) == 16 * kMB &&
                  rules::ConsolidateAt(128 * kMB) == 16 * kMB && rules::ConsolidateAt(136 * kMB) == 17 * kMB &&
                  rules::ConsolidateAt(341 * kMB) == 341 * kMB / 8,
              "the delta goes into the main file at an eighth of it, 16 MB at the least");
        Check(!rules::WholeAtStart(true, 341 * kMB, 0) && !rules::WholeAtStart(false, 341 * kMB, 0),
              "a start that found no delta has nothing to put together");
        Check(!rules::WholeAtStart(true, 341 * kMB, 341 * kMB / 8 - 1) &&
                  rules::WholeAtStart(true, 341 * kMB, 341 * kMB / 8),
              "a start writes the two as one file once the delta is an eighth of the main file");
        Check(!rules::WholeAtStart(true, 49 * kMB, 16 * kMB - 1) && rules::WholeAtStart(true, 49 * kMB, 16 * kMB) &&
                  rules::WholeAtStart(true, 0, 16 * kMB),
              "16 MB at the least");
        Check(rules::WholeAtStart(true, 341 * kMB, 2 * kMB, 2 * kMB) &&
                  !rules::WholeAtStart(true, 341 * kMB, 2 * kMB - 1, 2 * kMB) &&
                  !rules::WholeAtStart(true, 20 * kMB, 17 * kMB, 64 * kMB),
              "or the size MW2_PIPELINE_CACHE_DELTA_KB names");
        Check(rules::WholeAtStart(false, 341 * kMB, 1),
              "with no deltas kept, one an earlier run left goes into the main file at once");

        // The deltas are a chain: each write is of what no file holds, the
        // main file's objects and those of the deltas written before it. A
        // session of three writes over that main file: 3 new objects, 4 more,
        // and nothing more.
        {
            std::vector<Object> first = main;
            first.insert(first.begin() + 5, all.begin() + 40, all.begin() + 43);
            const std::vector<uint8_t> firstBlob = MesaBlob(first);
            rules::KeySet beside;
            const Extracted one = ExtractNew(firstBlob.data(), firstBlob.size(), known, &beside);
            Check(one.whole && one.objects == 43 && one.fresh == 3, "the first write of a session is the 3 objects it compiled");
            beside.Join(rules::KeysOf(one.blob.data(), one.blob.size()));
            Check(beside.Size() == 3, "which the next write knows a file to hold");

            const Extracted two = ExtractNew(grownBlob.data(), grownBlob.size(), known, &beside);
            std::vector<Object> second;
            Check(two.whole && two.objects == 47 && two.fresh == 4 && MesaLoad(two.blob.data(), two.blob.size(), second) &&
                      second.size() == 4,
                  "the second is the 4 compiled since, not the 7 the main file lacks");
            for (const Object& object : second)
                Check(std::find(all.begin() + 43, all.end(), object) != all.end(), "each of them one of the last 4");
            const rules::KeySet secondKeys = rules::KeysOf(two.blob.data(), two.blob.size());
            Check(secondKeys.NotIn(known, &beside) == 4, "a delta holds what the files before it do not");
            beside.Join(secondKeys);
            Check(beside.Size() == 7 && beside.NotIn(grownKeys) == 0, "and the two deltas hold the 7 between them");
            beside.Join(secondKeys);
            Check(beside.Size() == 7, "joined twice an object is still one");

            const Extracted three = ExtractNew(grownBlob.data(), grownBlob.size(), known, &beside);
            Check(three.whole && three.fresh == 0 && three.blob.empty(), "a third write with nothing compiled is no file");

            // A start loads the main file and every delta: all 47, each once.
            std::vector<Object> loadedAll = main, firstLoaded;
            Check(MesaLoad(one.blob.data(), one.blob.size(), firstLoaded) && firstLoaded.size() == 3, "the first delta loads");
            loadedAll.insert(loadedAll.end(), firstLoaded.begin(), firstLoaded.end());
            loadedAll.insert(loadedAll.end(), second.begin(), second.end());
            bool each = loadedAll.size() == all.size();
            for (const Object& object : all)
                each = each && std::count(loadedAll.begin(), loadedAll.end(), object) == 1;
            Check(each, "the main file and its two deltas are the 47 objects, each once");

            // The deltas as one (a start that found too many, a write that
            // found the chain full): all the main file lacks, which is what
            // one delta alone always held; and the ones it replaces are then
            // of no use, which is how a start tells what is left of them.
            const rules::KeySet asOne = rules::KeysOf(delta.blob.data(), delta.blob.size());
            Check(asOne.Size() == 7 && beside.NotIn(asOne) == 0 && asOne.NotIn(beside) == 0,
                  "written as one, the deltas are the same 7 objects");
            Check(secondKeys.NotIn(known, &asOne) == 0 && rules::KeysOf(one.blob.data(), one.blob.size()).NotIn(known, &asOne) == 0,
                  "and a delta left beside it holds nothing the files before it lack");
        }
        Check(rules::DeltaJoinsChain(0) && rules::DeltaJoinsChain(1) && rules::DeltaJoinsChain(31) &&
                  !rules::DeltaJoinsChain(32) && rules::kDeltaFilesMost == 32,
              "a main file has 32 deltas at the most: the 33rd write is the first again, of all the main file lacks");
        Check(!rules::DeltasAsOne(0) && !rules::DeltasAsOne(1) && !rules::DeltasAsOne(16) && rules::DeltasAsOne(17) &&
                  rules::kDeltaFilesKept < rules::kDeltaFilesMost,
              "a start leaves up to 16 deltas as they are and writes more as one");
        // Their sizes together are what a start holds against an eighth of the main file.
        Check(!rules::WholeAtStart(true, 341 * kMB, 5 * (8 * kMB)) && rules::WholeAtStart(true, 341 * kMB, 6 * (8 * kMB)),
              "six deltas of 8 MB beside 341 MB are the main file's to take in, five are not");
    }

    void CopyRule()
    {
        constexpr size_t kMB = size_t(1) << 20;
        for (const size_t megabytes : { size_t(0), size_t(1), size_t(105), size_t(250), size_t(400) })
        {
            const size_t size = megabytes * kMB, room = rules::CopyRoom(size);
            Check(room >= size + kMB, "the copy of a " + std::to_string(megabytes) +
                                          " MB cache has room for a megabyte made meanwhile");
            Check(room >= size + size / 64, "and for a sixty-fourth of the cache");
            Check(room <= size + size / 32 + kMB, "and is not a second cache");
        }
        // Thirteen maps in one launch (4 Dec 2026): 249,928 KB measured, and
        // the frame arena given back before the copy was made.
        Check(rules::CopyRoom(size_t(249928) << 10) - (size_t(249928) << 10) > 4 * kMB,
              "a 244 MB cache's copy has 4 MB and more for what is compiled meanwhile");

        constexpr size_t kHeader = rules::kDriverHeaderBytes;
        Check(rules::CopyTaken(true, false, 5000) == rules::Copy::Whole, "VK_SUCCESS is the whole cache");
        Check(rules::CopyTaken(false, true, 5000) == rules::Copy::Short,
              "VK_INCOMPLETE is a cache, short of what was made meanwhile: written, not dropped");
        Check(rules::CopyTaken(false, true, kHeader) == rules::Copy::Short, "down to the driver's header alone");
        Check(rules::CopyTaken(false, false, 5000) == rules::Copy::None, "an error is nothing to write");
        Check(rules::CopyTaken(false, true, 0) == rules::Copy::None &&
                  rules::CopyTaken(false, true, kHeader - 1) == rules::Copy::None,
              "VK_INCOMPLETE with less than the driver's header is nothing to write");
        Check(rules::CopyTaken(true, false, 0) == rules::Copy::None, "VK_SUCCESS with no bytes is nothing to write");
    }

    void CloseRule()
    {
        constexpr uint64_t kMB = 1u << 20;
        // A write is begun whenever there is time, whatever the cache's size:
        // WriteGoesOn is the only question the close asks (pipeline.cpp,
        // SaveCache), before the copy and at every piece. The cache of 325 MB
        // a player's console had on 14 Dec 2026 was refused by an estimate at
        // 32 MB a second, and the 341 MB the same card holds a month on was
        // written in 5.85 s.
        Check(rules::WriteGoesOn(0) && rules::WriteGoesOn(9999), "a write goes on through the 10 s it has");
        Check(!rules::WriteGoesOn(10000) && !rules::WriteGoesOn(14000), "and is given up from then on");
        // What follows it -- the piece at the card, at the slowest the card
        // has been (3 MB a second), and the half second of the end reports,
        // exit.txt and the exit -- has its time twice over.
        const uint64_t piece = vk::pipeline::cache_file::kPieceBytes * 1000 / (3 * kMB);
        Check(rules::kCloseWriteMs + 2 * (piece + 500) <= rules::kCloseAllowedMs,
              "the write's time leaves the rest of the close twice what it takes");
        // MW2_PIPELINE_CACHE_CLOSE_MS: another time for it.
        Check(rules::WriteGoesOn(299, 300) && !rules::WriteGoesOn(300, 300), "the write's time can be set");
    }

    // A write in play that failed, and when the next is tried
    // (pipeline_cache_rules.h).
    void FailedWriteRule()
    {
        Check(rules::FailedWriteWaitMs(0) == 0 && rules::WriteAfterFailures(0, 0),
              "with no write failed none waits");
        const uint64_t want[] = { 10000, 20000, 40000, 80000, 160000, 320000, 600000 };
        bool doubled = rules::kFailedWritesMost == 8;
        for (int n = 1; n < rules::kFailedWritesMost && doubled; ++n) doubled = rules::FailedWriteWaitMs(n) == want[n - 1];
        Check(doubled, "after a failed write the next waits 10 s, then twice as long each time, 10 minutes at most");
        Check(!rules::WriteAfterFailures(1, 9999) && rules::WriteAfterFailures(1, 10000) &&
                  !rules::WriteAfterFailures(3, 39999) && rules::WriteAfterFailures(3, 40000) &&
                  !rules::WriteAfterFailures(7, 599999) && rules::WriteAfterFailures(7, 600000),
              "none is tried before its wait is over, and one is when it is");
        Check(rules::FailedWriteWaitMs(8) == rules::kNoMoreWrites && !rules::WriteAfterFailures(8, ~uint64_t(0) - 1) &&
                  !rules::WriteAfterFailures(9, 3600000),
              "after the eighth in a row none is tried again in the run");
        // The saver as it calls, every 10 s for an hour, with a card that
        // refuses every write: it copied the cache and wrote 361 times.
        const auto hour = [](bool heals) {
            int writes = 0, failures = 0;
            uint64_t failedAt = 0, lastAt = 0;
            for (uint64_t at = 0; at <= 3600000; at += 10000)
            {
                if (!rules::WriteAfterFailures(failures, at - failedAt)) continue;
                ++writes;
                lastAt = at;
                // The card that heals takes the fourth write and every one after.
                if (heals && writes >= 4) failures = 0;
                else ++failures, failedAt = at;
            }
            return std::pair<int, uint64_t>(writes, lastAt);
        };
        Check(hour(false) == std::pair<int, uint64_t>(8, 1230000),
              "a card that refuses every write is written to 8 times in an hour, the last 1230 s in, and not 361 times");
        // 3 failed (at 0, 10, 30 s), the fourth done at 70 s; from there the
        // saver's every call may write again (PlayWriteDue says which do).
        Check(hour(true) == std::pair<int, uint64_t>(3 + (3600000 - 70000) / 10000 + 1, 3600000),
              "a write that is done starts the count again");
    }

    // When the cache is written while the game is played (pipeline_cache_rules.h).
    void PlayWriteRule()
    {
        constexpr uint64_t kMB = 1u << 20;
        // The Switch's: 1 MB more than the file has, 120 s after the last
        // write, at a menu; in a level only 48 MB, and none of it before the
        // 120 s.
        const rules::PlayWrite& s = rules::kSwitchPlayWrite;
        Check(s.growthBytes == kMB && s.everyMs == 120000 && s.quietMs == 0 && s.burstBytes == 48 * kMB &&
                  s.safePointsOnly,
              "the Switch's rule is the one the comment says");
        Check(!rules::PlayWriteDue(s, kMB - 1, 200000, 60000), "1 MB less a byte is not worth a write");
        Check(rules::PlayWriteDue(s, kMB, 120000, 60000), "1 MB, 120 s on, at a menu, is");
        Check(!rules::PlayWriteDue(s, kMB, 119999, 60000), "not 120 s after the last write");
        // A first run's workers compile through every lobby and scoreboard:
        // with a wait for 3 s without a compile nothing was written before
        // the 48 MB, 616 s into the run.
        Check(rules::PlayWriteDue(s, kMB, 120000, 0) && rules::PlayWriteDue(s, 30 * kMB, 400000, 0),
              "whether or not the game is compiling");
        Check(!rules::PlayWriteDue(s, 48 * kMB, 119999, 0), "48 MB are not written within the 120 s either");
        // In a level nothing is written but the 48 MB: a menu is where the
        // card is not the title's.
        Check(!rules::PlayWriteDue(s, kMB, 200000, 60000, true) && !rules::PlayWriteDue(s, 48 * kMB - 1, 200000, 60000, true),
              "no write of less than 48 MB while a level loads or is drawn, however quiet");
        Check(rules::PlayWriteDue(s, 48 * kMB, 120000, 0, true) && !rules::PlayWriteDue(s, 48 * kMB, 119999, 0, true),
              "48 MB are written in a level, 120 s after the last write");
        // A rule that waits for the compiling to be over, as the Switch's did.
        rules::PlayWrite quiet = s;
        quiet.growthBytes = 8 * kMB;
        quiet.quietMs = 3000;
        Check(!rules::PlayWriteDue(quiet, 8 * kMB, 200000, 2999) && rules::PlayWriteDue(quiet, 8 * kMB, 200000, 3000) &&
                  !rules::PlayWriteDue(quiet, 8 * kMB - 1, 200000, 60000),
              "a rule with a quiet waits for it");
        Check(rules::PlayWriteDue(quiet, 48 * kMB, 120000, 0) && !rules::PlayWriteDue(quiet, 48 * kMB - 1, 200000, 2999),
              "unless its burst is unwritten");
        // The copy a write in play is made from leaves the heap 128 MB.
        Check(rules::RoomInPlay(50 * kMB + rules::kPlayHeadroomBytes, 50 * kMB) &&
                  !rules::RoomInPlay(50 * kMB + rules::kPlayHeadroomBytes - 1, 50 * kMB) &&
                  rules::kPlayHeadroomBytes == 128 * kMB,
              "a copy is made in play where 128 MB of the heap stay free beside it");
        Check(!rules::RoomInPlay(10 * kMB, 50 * kMB) && !rules::RoomInPlay(0, 1),
              "and not where the heap has less than the copy");
        // The cache of 341 MB: 961 MB of heap free at the first menu of a
        // start, 431 MB three levels in.
        Check(rules::RoomInPlay(961 * kMB, rules::CopyRoom(341 * kMB)) &&
                  !rules::RoomInPlay(431 * kMB, rules::CopyRoom(341 * kMB)),
              "a 341 MB cache has its copy at a start's first menu and not three levels in");
        // The phones write as soon as there is anything, as they always did.
        const rules::PlayWrite phones;
        Check(rules::PlayWriteDue(phones, 0, 0, 0) && rules::PlayWriteDue(phones, 1, 0, 0),
              "a phone's cache is written whenever it is asked");
        // A write that is due stays due as the cache grows and time goes by.
        bool ordered = true;
        for (uint64_t unsaved = 0; unsaved <= 64 * kMB; unsaved += kMB)
            for (uint64_t since = 0; since <= 240000; since += 5000)
                for (uint64_t compile = 0; compile <= 10000; compile += 500)
                    for (const bool inLevel : { false, true })
                        if (rules::PlayWriteDue(s, unsaved, since, compile, inLevel))
                            ordered = ordered && rules::PlayWriteDue(s, unsaved + kMB, since, compile, inLevel) &&
                                      rules::PlayWriteDue(s, unsaved, since + 5000, compile, inLevel);
        Check(ordered, "a write that is due stays due as the cache grows and time goes by");
        // Paced, a write of 48 MB in a level pauses 2.4 s in all, in pieces a fraction of the close's.
        Check((48 * kMB / rules::kPlayPieceBytes) * rules::kPlayPauseMs <= 3000,
              "the pauses of a 48 MB write in a level come to three seconds at most");
        Check(rules::kPlayPieceBytes <= vk::pipeline::cache_file::kPieceBytes / 4,
              "a piece in a level is a fraction of the close's");
    }

    namespace file = vk::pipeline::cache_file;

    // A run that ends: thrown through cache_file's code, as the system taking
    // the process away cuts it off.
    struct Ended {};

    // What is on the card where a file has its length and not yet its bytes.
    constexpr uint8_t kUnwritten = 0xEE;

    // Files in memory, as unkind as a card may be to a run that ends. The
    // operation numbered `endAt` (from 1) is the one the run does not
    // survive:
    //   * a write has made the file as long as it was going to be and put
    //     half its bytes there;
    //   * a flush has not been made, and the piece written last, which the
    //     system still held in memory, is not on the card: the file has its
    //     length and not those bytes;
    //   * any other has done nothing.
    // `failing` names an operation that fails instead, from its `failFrom`th
    // time on: "create", "write" (which puts half its bytes down), "flush",
    // "close", "rename", "remove <path>".
    struct FakeFiles
    {
        using Handle = int;
        std::map<std::string, std::vector<uint8_t>> files;
        std::map<Handle, std::string> open;
        std::map<Handle, size_t> lastPiece;
        // False: Horizon's file system, which will not rename over a file.
        bool renameReplaces = true;
        int operations = 0, endAt = 0, handles = 0;
        std::string failing;
        int failFrom = 1, failed = 0;
        std::string why;

        void Begin()
        {
            if (++operations == endAt) throw Ended{};
        }
        bool Fails(const std::string& what)
        {
            if (what != failing || ++failed < failFrom) return false;
            why = what + " failed";
            return true;
        }
        Handle Create(const std::string& path)
        {
            Begin();
            if (Fails("create")) return 0;
            files[path].clear();
            open[++handles] = path;
            return handles;
        }
        bool Write(Handle f, const void* bytes, size_t size)
        {
            const uint8_t* from = static_cast<const uint8_t*>(bytes);
            std::vector<uint8_t>& to = files[open.at(f)];
            const bool ends = ++operations == endAt, fails = !ends && Fails("write");
            to.insert(to.end(), from, from + (ends || fails ? size / 2 : size));
            if (ends)
            {
                to.insert(to.end(), size - size / 2, kUnwritten);
                throw Ended{};
            }
            lastPiece[f] = fails ? size / 2 : size;
            return !fails;
        }
        bool Flush(Handle f)
        {
            if (++operations == endAt)
            {
                std::vector<uint8_t>& to = files[open.at(f)];
                std::fill(to.end() - std::ptrdiff_t(std::min(lastPiece[f], to.size())), to.end(), kUnwritten);
                throw Ended{};
            }
            return !Fails("flush");
        }
        bool Close(Handle f)
        {
            Begin();
            open.erase(f);
            return !Fails("close");
        }
        bool Exists(const std::string& path) { return files.count(path) != 0; }
        uint64_t Size(const std::string& path)
        {
            const auto found = files.find(path);
            return found == files.end() ? 0 : found->second.size();
        }
        bool Remove(const std::string& path)
        {
            Begin();
            if (Fails("remove " + path)) return false;
            files.erase(path);
            return true;
        }
        bool Rename(const std::string& from, const std::string& to)
        {
            Begin();
            if (Fails("rename")) return false;
            if (!files.count(from) || (!renameReplaces && files.count(to)))
            {
                why = "rename refused";
                return false;
            }
            std::vector<uint8_t> bytes = std::move(files[from]);
            files.erase(from);
            files[to] = std::move(bytes);
            return true;
        }
        const std::string& Why() const { return why; }
    };

    const std::string kCache = "cache/pipeline.vkcache";
    const std::string kPartial = file::PartialOf(kCache);
    const std::string kFinished = file::FinishedOf(kCache);
    constexpr size_t kTestPiece = 16;

    // The test's cache file: its payload's length, then the payload, as the
    // runtime's header gives the length of what follows it.
    std::vector<uint8_t> Head(size_t payload)
    {
        std::vector<uint8_t> head(8);
        const uint64_t length = payload;
        std::memcpy(head.data(), &length, 8);
        return head;
    }
    std::vector<uint8_t> Payload(size_t size, uint8_t seed)
    {
        std::vector<uint8_t> out(size);
        for (size_t i = 0; i < size; i++) out[i] = uint8_t(seed + i * 31);
        return out;
    }
    std::vector<uint8_t> File(const std::vector<uint8_t>& payload)
    {
        std::vector<uint8_t> out = Head(payload.size());
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    }
    // What the runtime's header can say of a file: that it is as long as it
    // says. Not that its bytes are there.
    bool LooksWhole(const std::vector<uint8_t>& bytes)
    {
        uint64_t length = 0;
        if (bytes.size() < 8) return false;
        std::memcpy(&length, bytes.data(), 8);
        return bytes.size() == 8 + length;
    }

    // A write as it is tried: given up before piece `stopBefore` (from 0; -1
    // never), or with an operation failing.
    struct Attempt
    {
        const char* name;
        int stopBefore = -1;
        const char* failing = "";
        int failFrom = 1;
    };

    // What an earlier run left beside the cache.
    enum class Beside
    {
        Nothing,
        Unfinished,   // a `.partial` a few bytes long
        Lookalike,    // a `.partial` with its whole length: a run that ended in its last piece
        Finished,     // a `.new` a start could not put in place
    };
    const std::vector<uint8_t> kStub = { 9, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3 };
    const std::vector<uint8_t> kLookalike = File(Payload(60, 0x33));
    const std::vector<uint8_t> kEarlier = File(Payload(44, 0x55));

    struct Outcome
    {
        FakeFiles files;
        file::Result result;
        bool ended = false;
    };

    // `payload` written over `old` (null: no file yet) with `beside` there;
    // ended at operation `endAt`.
    Outcome Write(const Attempt& attempt, bool renameReplaces, const std::vector<uint8_t>* old, Beside beside,
                  const std::vector<uint8_t>& payload, int endAt)
    {
        Outcome out;
        FakeFiles& files = out.files;
        files.renameReplaces = renameReplaces;
        if (old) files.files[kCache] = *old;
        if (beside == Beside::Unfinished) files.files[kPartial] = kStub;
        if (beside == Beside::Lookalike) files.files[kPartial] = kLookalike;
        if (beside == Beside::Finished) files.files[kFinished] = kEarlier;
        files.endAt = endAt;
        files.failing = attempt.failing;
        files.failFrom = attempt.failFrom;
        const std::vector<uint8_t> head = Head(payload.size());
        int piece = 0;
        try
        {
            out.result = file::Replace(files, kCache, head.data(), head.size(), payload.data(), payload.size(),
                                       [&] { return piece++ != attempt.stopBefore; }, kTestPiece);
        }
        catch (const Ended&)
        {
            out.ended = true;
        }
        return out;
    }

    // The caches a start may find under the cache's name: null for none.
    using Caches = std::vector<const std::vector<uint8_t>*>;

    // The starts after a run: Settle ended at operation `first`, the start
    // after that at `second`, and the third left to run (0: not ended). True
    // when the cache's name then holds one of `may`, whole, with nothing
    // beside it. `is`: which.
    bool NextStarts(FakeFiles files, const Caches& may, int first, int second,
                    const std::vector<uint8_t>** is = nullptr)
    {
        const auto valid = [&files](const std::string& finished) { return LooksWhole(files.files.at(finished)); };
        files.open.clear();
        files.failing.clear();
        for (const int endAt : { first, second, 0 })
        {
            files.operations = 0;
            files.endAt = endAt;
            try
            {
                file::Settle(files, kCache, valid);
            }
            catch (const Ended&)
            {
            }
        }
        if (files.files.count(kPartial) || files.files.count(kFinished)) return false;
        const auto found = files.files.find(kCache);
        for (const std::vector<uint8_t>* cache : may)
            if (cache ? found != files.files.end() && found->second == *cache : found == files.files.end())
            {
                if (is) *is = cache;
                return true;
            }
        return false;
    }

    void FileProtocol()
    {
        const std::vector<uint8_t> old = File(Payload(52, 0x11));
        const std::vector<uint8_t> payload = Payload(100, 0x77);   // seven pieces of 16 after the header's one
        const std::vector<uint8_t> fresh = File(payload);
        Check(LooksWhole(old) && LooksWhole(fresh) && LooksWhole(kLookalike) && LooksWhole(kEarlier) &&
                  !LooksWhole(kStub),
              "the test's files say how long they are meant to be");

        enum class Expect { Done, GivenUp, AsItWas, Beside };
        const Attempt attempts[] = {
            { "written through" },
            { "given up before its first piece", 0 },
            { "given up after the header", 1 },
            { "given up half way", 4 },
            { "given up before its last piece", 7 },
            { "that cannot be made", -1, "create" },
            { "whose first piece the card refuses", -1, "write" },
            { "whose fifth piece the card refuses", -1, "write", 5 },
            { "that cannot be pushed to the card", -1, "flush" },
            { "that cannot be closed", -1, "close" },
            { "that cannot be renamed", -1, "rename" },
            { "that cannot be renamed a second time", -1, "rename", 2 },
            { "that cannot be renamed a third time", -1, "rename", 3 },
            { "whose old file cannot be removed", -1, "remove cache/pipeline.vkcache" },
            { "beside a finished copy that cannot be removed", -1, "remove cache/pipeline.vkcache.new" },
        };
        const struct
        {
            Beside beside;
            const char* name;
        } besides[] = { { Beside::Nothing, "" },
                        { Beside::Unfinished, ", an unfinished write beside it" },
                        { Beside::Lookalike, ", a write beside it that ended in its last piece" },
                        { Beside::Finished, ", a finished copy beside it that no start put in place" } };
        int scenarios = 0, runs = 0;
        for (const bool renameReplaces : { true, false })
            for (const bool hadOld : { true, false })
                for (const auto& [beside, besideName] : besides)
                    for (const Attempt& attempt : attempts)
                    {
                        scenarios++;
                        const std::vector<uint8_t>* before = hadOld ? &old : nullptr;
                        const std::string where =
                            std::string(" (a write ") + attempt.name +
                            (renameReplaces ? ", a rename that replaces" : ", Horizon's rename") +
                            (hadOld ? ", a cache there before" : ", no cache before") + besideName + ")";
                        // Under the cache's name after any start: what was
                        // there, what was written, or what an earlier run
                        // had finished. Never anything else.
                        Caches may = { before, &fresh };
                        if (beside == Beside::Finished) may.push_back(&kEarlier);

                        // What is to come of it. Only Horizon's rename, with
                        // a file to replace, takes the steps past the first
                        // rename: the finished name, the old file's removal,
                        // the rename into place.
                        const bool steps = !renameReplaces && hadOld;
                        const std::string failing = attempt.failing;
                        Expect expect = Expect::Done;
                        if (attempt.stopBefore >= 0) expect = Expect::GivenUp;
                        else if (failing == "create" || failing == "write" || failing == "flush" || failing == "close")
                            expect = Expect::AsItWas;
                        else if (failing == "rename")
                            expect = attempt.failFrom == 1 || (steps && attempt.failFrom == 2) ? Expect::AsItWas
                                     : steps ? Expect::Beside : Expect::Done;
                        else if (failing == "remove " + kCache) expect = steps ? Expect::Beside : Expect::Done;
                        else if (failing == "remove " + kFinished)
                            expect = beside == Beside::Finished ? Expect::AsItWas : Expect::Done;

                        // Left to run: what it says, and what is there.
                        const Outcome whole = Write(attempt, renameReplaces, before, beside, payload, 0);
                        const FakeFiles& files = whole.files;
                        const file::Result& result = whole.result;
                        const auto holds = [&files](const std::string& name, const std::vector<uint8_t>& bytes) {
                            return files.files.count(name) && files.files.at(name) == bytes;
                        };
                        const bool isOld = hadOld ? holds(kCache, old) : !files.files.count(kCache);
                        const std::vector<uint8_t>* next = nullptr;
                        const bool starts = NextStarts(files, may, 0, 0, &next);
                        switch (expect)
                        {
                        case Expect::Done:
                            Check(result.how == file::Wrote::Done && result.bytes == fresh.size() && !result.whole,
                                  "it says it is written" + where);
                            Check(holds(kCache, fresh) && files.files.size() == 1,
                                  "the cache is the new one and nothing is left beside it" + where);
                            break;
                        case Expect::GivenUp:
                        {
                            Check(result.how == file::Wrote::GivenUp, "it says it was given up" + where);
                            Check(isOld && !files.files.count(kPartial),
                                  "the cache is as it was and nothing of the write is left beside it" + where);
                            const size_t pieces = size_t(attempt.stopBefore);
                            Check(result.bytes == (pieces ? 8 + (pieces - 1) * kTestPiece : 0),
                                  "it says how much had reached the card" + where);
                            Check(starts && next != &fresh, "and the next start does not read it" + where);
                            break;
                        }
                        case Expect::AsItWas:
                        {
                            Check(result.how == file::Wrote::Failed && result.step[0] && !result.why.empty() &&
                                      !result.whole,
                                  "it says it failed, at what, and what the files said" + where);
                            // What could not even be made leaves what a dead
                            // run had left there to the next start.
                            const bool untouched = failing == "create" &&
                                                   (beside == Beside::Unfinished || beside == Beside::Lookalike);
                            Check(isOld && (untouched || !files.files.count(kPartial)),
                                  "the cache is as it was and nothing of the write is left beside it" + where);
                            Check(starts && next != &fresh, "and the next start does not read it" + where);
                            break;
                        }
                        case Expect::Beside:
                            Check(result.how == file::Wrote::Failed && result.step[0] && result.whole,
                                  "it says it failed, at what, and that the new cache is whole beside the name" +
                                      where);
                            Check(holds(kFinished, fresh) && !files.files.count(kPartial),
                                  "the new cache is there under its finished name" + where);
                            Check(starts && next == &fresh, "and the next start takes it up" + where);
                            break;
                        }
                        Check(files.open.empty(), "no file is left open" + where);
                        Check(starts, "the next start finds a whole cache" + where);

                        // Ended at each of its operations in turn, and the
                        // two starts after it each at each of their own.
                        int torn = 0;
                        for (int endAt = 1; endAt <= files.operations; endAt++)
                        {
                            const Outcome cut = Write(attempt, renameReplaces, before, beside, payload, endAt);
                            if (!cut.ended) torn++;
                            for (int first = 0; first <= 5; first++)
                                for (int second = 0; second <= 5; second++, runs++)
                                    if (!NextStarts(cut.files, may, first, second)) torn++;
                        }
                        Check(files.operations >= 1 && torn == 0,
                              "ended at any of its " + std::to_string(files.operations) +
                                  " operations, the starts after it find the old cache or the new one whole" + where);
                    }
        Check(scenarios == 2 * 2 * 4 * 15 && runs > 50000,
              "every write was tried on both file systems, with and without a cache, beside each thing a run can"
              " leave (" + std::to_string(scenarios) + " writes, " + std::to_string(runs) + " runs ended)");

        // What a start makes of what it finds.
        const auto settle = [&](bool hasFile, const std::vector<uint8_t>* partial, const std::vector<uint8_t>* finished,
                                bool renameReplaces) {
            FakeFiles files;
            files.renameReplaces = renameReplaces;
            if (hasFile) files.files[kCache] = old;
            if (partial) files.files[kPartial] = *partial;
            if (finished) files.files[kFinished] = *finished;
            const file::Found found = file::Settle(
                files, kCache, [&files](const std::string& p) { return LooksWhole(files.files.at(p)); });
            return std::pair<file::Found, FakeFiles>(found, files);
        };
        const std::vector<uint8_t> cut(fresh.begin(), fresh.begin() + 40);
        // Its whole length, and its last piece never on the card.
        std::vector<uint8_t> lastPieceLost = fresh;
        std::fill(lastPieceLost.end() - 4, lastPieceLost.end(), kUnwritten);
        for (const bool renameReplaces : { true, false })
        {
            const std::string on = renameReplaces ? " (a rename that replaces)" : " (Horizon's rename)";
            auto [found, files] = settle(true, nullptr, nullptr, renameReplaces);
            Check(!found.unfinished && found.how == file::Settled::Nothing && files.operations == 0 &&
                      files.files.at(kCache) == old,
                  "a start with nothing beside the cache touches nothing" + on);
            std::tie(found, files) = settle(true, &cut, nullptr, renameReplaces);
            Check(found.unfinished && found.unfinishedBytes == cut.size() && found.how == file::Settled::Nothing &&
                      files.files.at(kCache) == old && files.files.size() == 1,
                  "a write that never finished is removed and the cache read as it was" + on);
            std::tie(found, files) = settle(false, &cut, nullptr, renameReplaces);
            Check(found.unfinished && files.files.empty(),
                  "a first write that never finished is removed: no cache, not a broken one" + on);
            for (const std::vector<uint8_t>* looks : std::initializer_list<const std::vector<uint8_t>*>{ &lastPieceLost, &fresh })
            {
                std::tie(found, files) = settle(true, looks, nullptr, renameReplaces);
                Check(LooksWhole(*looks) && found.unfinished && found.how == file::Settled::Nothing &&
                          files.files.at(kCache) == old && files.files.size() == 1,
                      "a file a run was still writing is not a cache, though it has its whole length" + on);
            }
            std::tie(found, files) = settle(false, nullptr, &fresh, renameReplaces);
            Check(!found.unfinished && found.how == file::Settled::TakenUp && found.bytes == fresh.size() &&
                      files.files.at(kCache) == fresh && files.files.size() == 1,
                  "a finished cache whose old file was already gone is put in place" + on);
            std::tie(found, files) = settle(true, nullptr, &fresh, renameReplaces);
            Check(found.how == file::Settled::TakenUp && files.files.at(kCache) == fresh && files.files.size() == 1,
                  "a finished cache beside the one it was to replace is the newer and takes its place" + on);
            std::tie(found, files) = settle(true, &cut, &fresh, renameReplaces);
            Check(found.unfinished && found.how == file::Settled::TakenUp && files.files.at(kCache) == fresh &&
                      files.files.size() == 1,
                  "with an unfinished write beside both, that goes and the finished one is taken up" + on);
            std::tie(found, files) = settle(true, nullptr, &cut, renameReplaces);
            Check(found.how == file::Settled::Removed && found.bytes == cut.size() &&
                      files.files.at(kCache) == old && files.files.size() == 1,
                  "a finished file that is no cache this device reads is removed and the cache read as it was" + on);
        }
        {
            FakeFiles files;
            files.renameReplaces = false;
            files.files[kCache] = old;
            files.files[kFinished] = fresh;
            files.failing = "rename";
            const file::Found found = file::Settle(
                files, kCache, [&files](const std::string& p) { return LooksWhole(files.files.at(p)); });
            Check(found.how == file::Settled::Left && files.files.at(kFinished) == fresh && !found.why.empty(),
                  "a finished cache that cannot be put in place stays where it is, and the start says why");
            Check(found.gone && !files.files.count(kCache),
                  "where the old file was removed for it first, the start knows there is no cache to read");
        }
        {
            FakeFiles files;
            files.renameReplaces = false;
            files.files[kCache] = old;
            files.files[kFinished] = fresh;
            files.failing = "remove " + std::string(kCache);
            const file::Found found = file::Settle(
                files, kCache, [&files](const std::string& p) { return LooksWhole(files.files.at(p)); });
            Check(found.how == file::Settled::Left && !found.gone && files.files.at(kCache) == old &&
                      files.files.at(kFinished) == fresh,
                  "where the old file could not be removed either, it is the cache the start reads");
        }

        // goOn is asked before every piece and no oftener.
        {
            FakeFiles files;
            const std::vector<uint8_t> head = Head(payload.size());
            int asked = 0;
            file::Replace(files, kCache, head.data(), head.size(), payload.data(), payload.size(),
                          [&] { asked++; return true; }, kTestPiece);
            Check(asked == 8, "a write of eight pieces asks eight times whether to go on");
            asked = 0;
            file::Replace(files, kCache, head.data(), head.size(), nullptr, 0, [&] { asked++; return true; }, kTestPiece);
            Check(asked == 1 && files.files.at(kCache) == head, "a file of one part is one piece");
        }
    }

    // A write that is read back before it is put in place (cache_file.h,
    // Replace): what the card holds is asked about once, of the `.partial`,
    // after the file is closed, and an answer of no puts nothing in place.
    void VerifiedWrite()
    {
        const std::vector<uint8_t> old = File(Payload(52, 0x11));
        const std::vector<uint8_t> payload = Payload(100, 0x77);
        const std::vector<uint8_t> head = Head(payload.size());
        for (const bool renameReplaces : { true, false })
            for (const bool holds : { true, false })
            {
                const std::string where = std::string(holds ? " (the card holds it" : " (the card does not hold it") +
                                          (renameReplaces ? ", a rename that replaces)" : ", Horizon's rename)");
                FakeFiles files;
                files.renameReplaces = renameReplaces;
                files.files[kCache] = old;
                int asked = 0, closedWhenAsked = 0;
                std::string of;
                const file::Result result = file::Replace(
                    files, kCache, head.data(), head.size(), payload.data(), payload.size(), [] { return true; },
                    kTestPiece, [&](const std::string& partial) {
                        asked++;
                        of = partial;
                        closedWhenAsked = int(files.open.empty());
                        return holds && files.files.at(partial).size() == head.size() + payload.size();
                    });
                Check(asked == 1 && of == kPartial, "the card is asked about the .partial, once" + where);
                Check(closedWhenAsked == 1, "and after it is closed" + where);
                if (holds)
                {
                    Check(result.how == file::Wrote::Done && files.files.at(kCache) == File(payload),
                          "a file the card holds is put in place" + where);
                    continue;
                }
                Check(result.how == file::Wrote::Failed && std::string(result.step).find("not what was written") !=
                                                               std::string::npos,
                      "a file it does not is a failed write that says so" + where);
                Check(files.files.at(kCache) == old, "the cache is as it was" + where);
                Check(!files.files.count(kPartial) && !files.files.count(kFinished),
                      "and nothing is left beside it" + where);
            }
        // Given up, or failed, before the file is whole: nothing to read back.
        {
            FakeFiles files;
            int asked = 0;
            file::Replace(files, kCache, head.data(), head.size(), payload.data(), payload.size(), [] { return false; },
                          kTestPiece, [&](const std::string&) { return asked++ >= 0; });
            Check(asked == 0, "a write given up is not read back");
            FakeFiles failing;
            failing.failing = "flush";
            failing.failFrom = 1;
            file::Replace(failing, kCache, head.data(), head.size(), payload.data(), payload.size(),
                          [] { return true; }, kTestPiece, [&](const std::string&) { return asked++ >= 0; });
            Check(asked == 0, "nor one the card did not take");
        }
    }

    std::vector<uint8_t> ReadFile(const std::string& path)
    {
        std::vector<uint8_t> out;
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return out;
        uint8_t block[65536];
        size_t got;
        while ((got = std::fread(block, 1, sizeof block, f)) > 0) out.insert(out.end(), block, block + got);
        std::fclose(f);
        return out;
    }

    void PlantFile(const std::string& path, const std::vector<uint8_t>& bytes)
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return;
        std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
    }

    // This machine's files with Horizon's rename, which will not go over a
    // file that is there.
    struct NoRenameOver : file::StdFiles
    {
        bool Rename(const std::string& from, const std::string& to)
        {
            if (Exists(to))
            {
                refused++;
                return false;
            }
            return file::StdFiles::Rename(from, to);
        }
        int refused = 0;
    };

    // The same steps on this machine's own files, in pieces of the size the
    // game writes.
    template <class Files>
    void RealFilesWith(Files& files, const std::string& on)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec) / "mw2_pipeline_cache_test";
        fs::remove_all(dir, ec);
        if (!fs::create_directories(dir, ec))
        {
            Check(false, "the test's folder can be made: " + ec.message());
            return;
        }
        const std::string path = (dir / "pipeline.vkcache").string(), partial = file::PartialOf(path),
                          finished = file::FinishedOf(path);
        const auto there = [](const std::string& p) {
            std::error_code e;
            return fs::exists(p, e);
        };
        const auto alone = [&] { return there(path) && !there(partial) && !there(finished); };
        const auto valid = [](const std::string& p) { return LooksWhole(ReadFile(p)); };
        const auto always = [] { return true; };

        const std::vector<uint8_t> first = Payload(3000, 0x21);
        std::vector<uint8_t> head = Head(first.size());
        file::Result r = file::Replace(files, path, head.data(), head.size(), first.data(), first.size(), always);
        Check(r.how == file::Wrote::Done && r.bytes == 8 + first.size(), "a first cache is written" + on);
        Check(ReadFile(path) == File(first) && alone(), "it reads back whole and nothing is left beside it" + on);

        // Two pieces and a part of a third.
        const std::vector<uint8_t> second = Payload(2 * file::kPieceBytes + 12345, 0x42);
        head = Head(second.size());
        int asked = 0;
        r = file::Replace(files, path, head.data(), head.size(), second.data(), second.size(), [&] {
            asked++;
            return true;
        });
        Check(r.how == file::Wrote::Done && asked == 4, "a cache of two pieces and a part is written in four" + on);
        Check(ReadFile(path) == File(second) && alone(), "it replaced the first, whole" + on);

        // Given up: before anything, and with two of its pieces at the card.
        const std::vector<uint8_t> third = Payload(3 * file::kPieceBytes, 0x63);
        head = Head(third.size());
        for (const int stopBefore : { 0, 3 })
        {
            int piece = 0;
            r = file::Replace(files, path, head.data(), head.size(), third.data(), third.size(),
                              [&] { return piece++ != stopBefore; });
            Check(r.how == file::Wrote::GivenUp && r.bytes == (stopBefore ? 8 + 2 * file::kPieceBytes : 0),
                  "a write given up before piece " + std::to_string(stopBefore) + " says so, and how far it was" + on);
            Check(ReadFile(path) == File(second) && alone(),
                  "the cache is as it was and nothing is left beside it" + on);
        }

        // What a run that died in a write left is written over, and what a
        // start could not put in place gives way to the newer cache.
        PlantFile(partial, { 1, 2, 3 });
        PlantFile(finished, File(third));
        head = Head(first.size());
        r = file::Replace(files, path, head.data(), head.size(), first.data(), first.size(), always);
        Check(r.how == file::Wrote::Done && ReadFile(path) == File(first) && alone(),
              "the next write goes over what earlier runs left beside the cache" + on);

        // A folder that is not there: said, with the file system's word.
        const std::string nowhere = (dir / "not" / "there" / "pipeline.vkcache").string();
        r = file::Replace(files, nowhere, head.data(), head.size(), first.data(), first.size(), always);
        Check(r.how == file::Wrote::Failed && r.step[0] && !r.why.empty() && !r.whole && !there(nowhere),
              "a cache that cannot be made says so: " + std::string(r.step) + " (" + r.why + ")" + on);

        // A start over what a run left.
        file::Found found = file::Settle(files, path, valid);
        Check(!found.unfinished && found.how == file::Settled::Nothing && ReadFile(path) == File(first),
              "nothing beside it: nothing done" + on);
        std::vector<uint8_t> cut = File(second);
        cut.resize(cut.size() / 2);
        PlantFile(partial, cut);
        found = file::Settle(files, path, valid);
        Check(found.unfinished && found.unfinishedBytes == cut.size() && found.how == file::Settled::Nothing &&
                  alone() && ReadFile(path) == File(first),
              "a write cut short is removed and the cache read as it was" + on);
        PlantFile(partial, File(second));
        found = file::Settle(files, path, valid);
        Check(found.unfinished && found.how == file::Settled::Nothing && alone() && ReadFile(path) == File(first),
              "a file a run was still writing is not a cache, though it has its whole length" + on);
        PlantFile(finished, File(second));
        found = file::Settle(files, path, valid);
        Check(found.how == file::Settled::TakenUp && found.bytes == 8 + second.size() && alone() &&
                  ReadFile(path) == File(second),
              "a finished cache beside the one it was to replace takes its place" + on);
        fs::remove(path, ec);
        PlantFile(finished, File(third));
        found = file::Settle(files, path, valid);
        Check(found.how == file::Settled::TakenUp && alone() && ReadFile(path) == File(third),
              "a finished cache whose old file was already gone is put in place" + on);
        PlantFile(finished, cut);
        found = file::Settle(files, path, valid);
        Check(found.how == file::Settled::Removed && alone() && ReadFile(path) == File(third),
              "a finished file that is no cache is removed and the cache read as it was" + on);

        fs::remove_all(dir, ec);
    }

    void RealFiles()
    {
        file::StdFiles files;
        RealFilesWith(files, " (this machine's files)");
        NoRenameOver horizon;
        RealFilesWith(horizon, " (this machine's files, Horizon's rename)");
        Check(horizon.refused >= 3, "Horizon's rename was refused where a file was there, and the cache replaced"
                                    " all the same");
    }

    // What is read back of a file just written, before it is put in place.
    void ReadBackRule()
    {
        constexpr size_t kMB = size_t(1) << 20, kPiece = rules::kReadBackPiece;
        // Every byte of a file of 1 MB or less, once and in order: what a
        // session adds to a cache that has been played with (498,518 bytes
        // on 14 Dec 2026).
        for (const size_t bytes : { size_t(0), size_t(1), kPiece - 1, kPiece, kPiece + 1, size_t(498518), kMB - 1, kMB })
        {
            const rules::ReadBack plan{ bytes };
            size_t at = 0;
            bool inOrder = plan.Whole();
            for (size_t i = 0; i < plan.Pieces(); i++)
            {
                inOrder = inOrder && plan.At(i) == at && plan.Count(i) > 0 && plan.Count(i) <= kPiece;
                at += plan.Count(i);
            }
            Check(inOrder && at == bytes, "a file of " + std::to_string(bytes) + " bytes is read back whole");
        }
        // Of a larger one sixteen pieces: the first at its start, the last at
        // its end, each further on than the one before and none past the end.
        for (const size_t bytes : { kMB + 1, 8 * kMB, size_t(49) * kMB, size_t(349727310), size_t(1900) * kMB })
        {
            const rules::ReadBack plan{ bytes };
            const size_t last = plan.Pieces() - 1;
            bool ok = !plan.Whole() && plan.Pieces() == rules::kReadBackPieces && plan.At(0) == 0 &&
                      plan.At(last) + plan.Count(last) == bytes;
            for (size_t i = 0; i < plan.Pieces(); i++)
                ok = ok && plan.Count(i) == kPiece && plan.At(i) + plan.Count(i) <= bytes &&
                     (i == 0 || plan.At(i) >= plan.At(i - 1) + kPiece);
            Check(ok, "a file of " + std::to_string(bytes) + " bytes is read back at its start, its end and"
                      " fourteen places between");
        }
    }
}

int main()
{
    KeepRule();
    DriverHeader();
    MesaStream();
    DeltaRule();
    CopyRule();
    CloseRule();
    FailedWriteRule();
    PlayWriteRule();
    FileProtocol();
    VerifiedWrite();
    ReadBackRule();
    RealFiles();
    std::printf("pipeline cache: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
