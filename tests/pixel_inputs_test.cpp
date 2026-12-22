// shader::PixelInputs::Live (MW2_LEAN_INPUTS): the interpolators a pixel
// program's module takes as inputs.
//
//   - a register the program writes before it reads it is no input; one it
//     reads first, or reads a component of that it has not written, or wrote
//     only under a predicate or in a block that runs on a condition, stays;
//   - a program with a jump, or with a register addressed by the loop
//     counter, keeps every input it had;
//   - the module declares exactly the inputs the translation names, so a
//     vertex shader's form made for them (shader::form) writes exactly what
//     the pixel module reads;
//   - PixelInputs::Named, the default, is the module as it was.
//
// The programs are put together here, of no title. What the narrower
// interface is worth on the chip is a console's to say.
#include "../runtime/gpu/vulkan/shader_translator.h"

#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
    int g_checks = 0, g_failed = 0;
    void Check(bool ok, const std::string& name, const char* what)
    {
        ++g_checks;
        if (ok) return;
        ++g_failed;
        std::printf("FAILED %s: %s\n", name.c_str(), what);
    }

    struct Ins
    {
        uint32_t w0, w1, w2;
        bool fetch = false;
    };
    // One control-flow instruction and the instructions it runs; `target` is
    // a jump's.
    struct Block
    {
        uint32_t opcode;
        std::vector<Ins> code;
        uint32_t target = 0;
    };
    constexpr uint32_t kExec = 1, kExecEnd = 2, kCondExec = 3, kCondJmp = 11;

    // The microcode's own layout: control flow in pairs of 48 bits to three
    // dwords, then the instructions, three dwords each, addressed in threes.
    std::vector<uint32_t> Assemble(const std::vector<Block>& blocks)
    {
        std::vector<uint64_t> flow;
        std::vector<uint32_t> body;
        uint32_t next = uint32_t(blocks.size() + 1) / 2;
        for (const Block& block : blocks)
        {
            uint64_t low = block.target;
            if (!block.code.empty())
            {
                uint32_t sequence = 0;
                for (size_t i = 0; i < block.code.size(); i++)
                    if (block.code[i].fetch) sequence |= 1u << (2 * i);
                low = next | (uint32_t(block.code.size()) << 12) | (sequence << 16);
                next += uint32_t(block.code.size());
            }
            flow.push_back(low | (uint64_t(block.opcode) << 44));
            for (const Ins& ins : block.code) body.insert(body.end(), { ins.w0, ins.w1, ins.w2 });
        }
        if (flow.size() % 2) flow.push_back(0);
        std::vector<uint32_t> words;
        for (size_t i = 0; i < flow.size(); i += 2)
        {
            words.push_back(uint32_t(flow[i]));
            words.push_back(uint32_t(flow[i] >> 32) | (uint32_t(flow[i + 1] & 0xFFFF) << 16));
            words.push_back(uint32_t(flow[i + 1] >> 16));
        }
        words.insert(words.end(), body.begin(), body.end());
        return words;
    }

    constexpr uint32_t kXyzw = 0x00, kXyxy = 0xA0, kXxxx = 0x6C;   // swizzles, each field relative to its place

    // dest.mask = a.swizzle + b.swizzle, all temporaries; the scalar half
    // keeps its last value and writes nothing.
    Ins Add(uint32_t dest, uint32_t mask, uint32_t a, uint32_t b, uint32_t swizzle = kXyzw)
    {
        return { dest | (mask << 16) | (50u << 26), (swizzle << 16) | (swizzle << 8),
                 (1u << 31) | (1u << 30) | (a << 16) | (b << 8) };
    }
    Ins Predicated(Ins ins) { ins.w1 |= 1u << 28; return ins; }
    // The colour: a.swizzle + b.swizzle.
    Ins Colour(uint32_t a, uint32_t b, uint32_t swizzle = kXyzw)
    {
        Ins ins = Add(0, 0xF, a, b, swizzle);
        ins.w0 |= 1u << 15;
        return ins;
    }
    // dest.x = the last scalar result, where there was none: nothing is stored.
    Ins KeepScalar(uint32_t dest) { return { (dest << 8) | (1u << 20) | (50u << 26), 0, 0 }; }
    Ins RelativeDestination(Ins ins) { ins.w0 |= 1u << 6; return ins; }
    Ins LoopAddressed(Ins fetch) { fetch.w0 |= 1u << 11; return fetch; }
    // dest.x = c0.x * temp, the scalar operation that names its temporary in
    // bits of its own: an odd temporary below 4 here.
    Ins MultiplyByConstant(uint32_t dest, uint32_t temp)
    {
        return { (dest << 8) | (1u << 20) | ((42u | (temp & 1)) << 26), temp & 0x3C, 0 };
    }
    // dest = the texture of slot 0 at source.xy; `keep` leaves dest.w as it was.
    Ins Sample(uint32_t dest, uint32_t source, bool keep = false)
    {
        return { 1u | (source << 5) | (dest << 12) | (0x24u << 26), keep ? 0xE88u : 0x688u, 1u << 14, true };
    }

    // The locations below 16 a module's variables of one storage class have.
    uint32_t Locations(const std::vector<uint32_t>& spirv, uint32_t storage)
    {
        constexpr uint32_t kOpVariable = 59, kOpDecorate = 71, kLocation = 30;
        std::map<uint32_t, uint32_t> locationOf;
        uint32_t mask = 0;
        for (int pass = 0; pass < 2; pass++)
            for (size_t at = 5; at < spirv.size();)
            {
                const uint32_t length = spirv[at] >> 16, op = spirv[at] & 0xFFFF;
                if (!length) return ~0u;
                const uint32_t* w = &spirv[at];
                if (pass == 0 && op == kOpDecorate && length >= 4 && w[2] == kLocation) locationOf[w[1]] = w[3];
                if (pass == 1 && op == kOpVariable && w[3] == storage)
                    if (const auto found = locationOf.find(w[2]); found != locationOf.end() && found->second < 16)
                        mask |= 1u << found->second;
                at += length;
            }
        return mask;
    }
    constexpr uint32_t kInput = 1, kOutput = 3;

    shader::Translation Pixel(const std::vector<uint32_t>& words, shader::PixelInputs inputs)
    {
        return shader::Translate(shader::Type::Pixel, words.data(), words.size(), false,
                                 shader::PixelRecord::Subgroup, shader::PixelConstants::Arena,
                                 shader::VertexOrder::Guest, shader::VertexArena::Storage,
                                 shader::PixelArena::Storage, shader::VertexConstants::Arena, 0, inputs);
    }

    struct Case
    {
        const char* name;
        std::vector<Block> blocks;
        uint32_t named, live;
    };
}

int main()
{
    const std::vector<Case> cases = {
        { "scratch written first",
          { { kExecEnd, { Add(5, 0xF, 0, 1), Colour(5, 5) } } }, 0x0023, 0x0003 },
        { "read in the instruction that writes it",
          { { kExecEnd, { Add(5, 0xF, 5, 0), Colour(5, 5) } } }, 0x0021, 0x0021 },
        { "read before written",
          { { kExecEnd, { Colour(5, 0), Add(5, 0xF, 0, 0) } } }, 0x0021, 0x0021 },
        { "two components written, four read",
          { { kExecEnd, { Add(5, 0x3, 0, 0), Colour(5, 5) } } }, 0x0021, 0x0021 },
        { "two components written, those two read",
          { { kExecEnd, { Add(5, 0x3, 0, 0), Colour(5, 5, kXyxy) } } }, 0x0021, 0x0001 },
        { "written in two halves, four read",
          { { kExecEnd, { Add(5, 0x3, 0, 0), Add(5, 0xC, 1, 1), Colour(5, 5) } } }, 0x0023, 0x0003 },
        { "written under a predicate",
          { { kExecEnd, { Predicated(Add(5, 0xF, 0, 0)), Colour(5, 5) } } }, 0x0021, 0x0021 },
        { "written in a block that runs on a condition",
          { { kCondExec, { Add(5, 0xF, 0, 0) } }, { kExecEnd, { Colour(5, 5) } } }, 0x0021, 0x0021 },
        { "written always, read in a block that runs on a condition",
          { { kExec, { Add(5, 0xF, 0, 0) } }, { kCondExec, { Add(6, 0xF, 5, 5) } }, { kExecEnd, { Colour(6, 6) } } },
          0x0061, 0x0041 },
        { "a jump",
          { { kCondJmp, {}, 2 }, { kExec, { Add(5, 0xF, 0, 1) } }, { kExecEnd, { Colour(5, 5) } } }, 0x0023, 0x0023 },
        { "a register addressed by the loop counter",
          { { kExecEnd, { Add(5, 0xF, 0, 1), Colour(5, 0x45) } } }, 0x0023, 0x0023 },
        { "the temporary of a scalar operation with a constant",
          { { kExecEnd, { MultiplyByConstant(7, 5), Add(5, 0xF, 0, 0), Colour(5, 7, kXxxx) } } }, 0x00A1, 0x0021 },
        { "a texture's coordinates and what it fetched",
          { { kExecEnd, { Sample(5, 1), Colour(5, 5) } } }, 0x0022, 0x0002 },
        { "a fetch that keeps a component",
          { { kExecEnd, { Sample(5, 1, true), Colour(5, 5) } } }, 0x0022, 0x0022 },
        { "nothing but inputs",
          { { kExecEnd, { Colour(0, 3) } } }, 0x0009, 0x0009 },
        { "a scalar retain_prev with no result to keep",
          { { kExecEnd, { KeepScalar(1), Colour(1, 1, kXxxx) } } }, 0x0002, 0x0002 },
        { "a relative destination",
          { { kExecEnd, { RelativeDestination(Add(5, 0xF, 0, 1)), Colour(5, 5) } } }, 0x0023, 0x0023 },
        { "a fetch whose register the loop counter addresses",
          { { kExecEnd, { LoopAddressed(Sample(5, 1)), Colour(5, 5) } } }, 0x0022, 0x0022 },
    };

    // One exec of a full vertex fetch from slot 0 into r1 (tests/shader_vertex_test.cpp).
    const uint32_t vertex[] = { 0x00011001, 0x00002000, 0, 0x00081000, 0x688u | (6u << 16), 8 };

    for (const Case& c : cases)
    {
        const std::string name = c.name;
        const std::vector<uint32_t> words = Assemble(c.blocks);
        const shader::Translation named = Pixel(words, shader::PixelInputs::Named);
        const shader::Translation live = Pixel(words, shader::PixelInputs::Live);
        const shader::Translation plain = shader::Translate(shader::Type::Pixel, words.data(), words.size());
        Check(named.ok && live.ok && plain.ok, name, "the program does not translate");
        if (!named.ok || !live.ok || !plain.ok) continue;

        Check(named.interpolatorMask == c.named, name, "Named: not every low temporary a source names");
        Check(live.interpolatorMask == c.live, name, "Live: not the interpolators read before they are written");
        if (named.interpolatorMask != c.named || live.interpolatorMask != c.live)
            std::printf("  %s: named %04X (expected %04X), live %04X (expected %04X)\n", c.name,
                        named.interpolatorMask, c.named, live.interpolatorMask, c.live);
        Check((live.interpolatorMask & ~named.interpolatorMask) == 0, name, "Live takes an input Named does not");
        Check(plain.spirv == named.spirv && plain.interpolatorMask == named.interpolatorMask, name,
              "the default is not Named");

        Check(Locations(named.spirv, kInput) == named.interpolatorMask, name, "Named: the module's inputs are not its mask");
        Check(Locations(live.spirv, kInput) == live.interpolatorMask, name, "Live: the module's inputs are not its mask");
        if (live.interpolatorMask == named.interpolatorMask)
            Check(live.spirv == named.spirv, name, "the same inputs, another module");
        else
            Check(live.spirv.size() < named.spirv.size(), name, "fewer inputs, no shorter a module");
        Check(live.colourMask == named.colourMask && live.textureMask == named.textureMask &&
              live.writesDepth == named.writesDepth, name, "Live changes what the program writes or samples");

        // The vertex shader's form made for each: it writes what the pixel
        // module reads, no more and no less.
        for (const shader::Translation* pixel : { &named, &live })
        {
            const shader::Translation form =
                shader::Translate(shader::Type::Vertex, vertex, std::size(vertex), false,
                                  shader::PixelRecord::Subgroup, shader::PixelConstants::Arena,
                                  shader::VertexOrder::Guest, shader::VertexArena::Storage,
                                  shader::PixelArena::Storage, shader::VertexConstants::Arena,
                                  shader::form::kFormed | shader::form::kRecord | pixel->interpolatorMask);
            Check(form.ok && Locations(form.spirv, kOutput) == Locations(pixel->spirv, kInput), name,
                  "the vertex form's outputs are not the pixel module's inputs");
        }
    }

    // A vertex program is the same module whichever is asked for.
    {
        const auto make = [&](shader::PixelInputs inputs) {
            return shader::Translate(shader::Type::Vertex, vertex, std::size(vertex), false,
                                     shader::PixelRecord::Subgroup, shader::PixelConstants::Arena,
                                     shader::VertexOrder::Guest, shader::VertexArena::Storage,
                                     shader::PixelArena::Storage, shader::VertexConstants::Arena, 0, inputs);
        };
        const shader::Translation named = make(shader::PixelInputs::Named), live = make(shader::PixelInputs::Live);
        Check(named.ok && live.ok && named.spirv == live.spirv && named.interpolatorMask == 0xFFFF &&
              live.interpolatorMask == 0xFFFF, "vertex", "a vertex program changes with the pixel inputs");
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
