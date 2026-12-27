#pragma once

#include "../ThirdParty/Vulkan/spirv.hpp"
#include "../ThirdParty/Vulkan/GLSL.std.450.h"
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <vector>

namespace sg::vulkan
{
inline constexpr uint32_t samples = 256, genes = 10, recordWords = 3 + 5 * genes, groupSize = 64;
inline constexpr int equationOpcodes = 12;
enum class Kernel { equation, neuralGradient, neuralInference, fftStage, equationGradient, typedGraph, recurrentGraph, mutatorInference, mutatorGradient, panelFFT, count };
inline constexpr uint32_t panelBins = 4096;
inline constexpr uint32_t typedInputs = 16, typedNodes = 256, typedRecord = 1 + 5 * typedNodes;
inline constexpr uint32_t neuralHeader = 17, neuralInput = 3, neuralOutput = 17;

// SPIR-V 1.0, Vulkan compute. Each invocation evaluates one sample of one
// memoryless CGP program. Recursive programs are excluded by the host.
inline std::vector<uint32_t> equationShader (Kernel kernel = Kernel::equation)
{
    using namespace spv;
    const bool equation = kernel == Kernel::equation || kernel == Kernel::equationGradient;
    const bool differentiate = kernel == Kernel::equationGradient;
    using Words = std::vector<uint32_t>;
    Words preamble, entry, annotations, types, declarations, body;
    uint32_t bound = 1;
    const auto id = [&] { return bound++; };
    const auto emit = [] (Words& section, Op op, std::initializer_list<uint32_t> operands)
    {
        section.push_back ((uint32_t (operands.size() + 1) << 16) | uint32_t (op));
        section.insert (section.end(), operands);
    };
    const auto glsl = id(), main = id(), globalId = id(), buffer = id();
    emit (preamble, OpCapability, { CapabilityShader });
    emit (preamble, OpExtInstImport, { glsl, 0x4c534c47, 0x6474732e, 0x3035342e, 0 });
    emit (preamble, OpMemoryModel, { AddressingModelLogical, MemoryModelGLSL450 });
    emit (entry, OpEntryPoint, { ExecutionModelGLCompute, main, 0x6e69616d, 0, globalId });
    emit (entry, OpExecutionMode, { main, ExecutionModeLocalSize, kernel == Kernel::recurrentGraph ? 1u : groupSize, 1, 1 });
    const auto voidType = id(), function = id(), u32 = id(), f32 = id(), boolean = id(), vec3u = id();
    const auto inputPtr = id(), runtime = id(), block = id(), blockPtr = id(), wordPtr = id();
    const auto registerArray = id(), registerPtr = id(), floatPtr = id(), registers = id();
    const auto tangent = id();
    emit (annotations, OpDecorate, { globalId, DecorationBuiltIn, BuiltInGlobalInvocationId });
    emit (annotations, OpDecorate, { runtime, DecorationArrayStride, 4 });
    emit (annotations, OpDecorate, { block, DecorationBufferBlock });
    emit (annotations, OpMemberDecorate, { block, 0, DecorationOffset, 0 });
    emit (annotations, OpDecorate, { buffer, DecorationDescriptorSet, 0 });
    emit (annotations, OpDecorate, { buffer, DecorationBinding, 0 });
    emit (types, OpTypeVoid, { voidType });
    emit (types, OpTypeFunction, { function, voidType });
    emit (types, OpTypeInt, { u32, 32, 0 });
    emit (types, OpTypeFloat, { f32, 32 });
    emit (types, OpTypeBool, { boolean });
    emit (types, OpTypeVector, { vec3u, u32, 3 });
    emit (types, OpTypePointer, { inputPtr, StorageClassInput, vec3u });
    emit (types, OpTypeRuntimeArray, { runtime, u32 });
    emit (types, OpTypeStruct, { block, runtime });
    emit (types, OpTypePointer, { blockPtr, StorageClassUniform, block });
    emit (types, OpTypePointer, { wordPtr, StorageClassUniform, u32 });
    std::map<uint32_t, uint32_t> constants;
    const auto integer = [&] (uint32_t v)
    {
        auto [p, inserted] = constants.try_emplace (v, 0);
        if (inserted)
        {
            p->second = id();
            emit (types, OpConstant, { u32, p->second, v });
        }
        return p->second;
    };
    const bool recurrent = kernel == Kernel::recurrentGraph;
    const bool typed = recurrent || kernel == Kernel::typedGraph;
    const auto length = integer (typed ? typedInputs + typedNodes : genes + 4);
    emit (types, OpTypeArray, { registerArray, f32, length });
    emit (types, OpTypePointer, { registerPtr, StorageClassFunction, registerArray });
    emit (types, OpTypePointer, { floatPtr, StorageClassFunction, f32 });
    emit (declarations, OpVariable, { inputPtr, globalId, StorageClassInput });
    emit (declarations, OpVariable, { blockPtr, buffer, StorageClassUniform });
    const auto real = [&] (float value)
    {
        const auto result = id();
        emit (types, OpConstant, { f32, result, std::bit_cast<uint32_t> (value) });
        return result;
    };
    const auto unary = [&] (Op op, uint32_t type, uint32_t a)
    {
        const auto result = id();
        emit (body, op, { type, result, a });
        return result;
    };
    const auto binary = [&] (Op op, uint32_t type, uint32_t a, uint32_t b)
    {
        const auto result = id();
        emit (body, op, { type, result, a, b });
        return result;
    };
    const auto address = [&] (uint32_t index)
    {
        const auto result = id();
        emit (body, OpAccessChain, { wordPtr, result, buffer, integer (0), index });
        return result;
    };
    const auto word = [&] (uint32_t index) { return unary (OpLoad, u32, address (index)); };
    const auto reg = [&] (uint32_t index, uint32_t bank = 0)
    {
        const auto result = id();
        emit (body, OpAccessChain, { floatPtr, result, bank == 0 ? registers : bank, index });
        return result;
    };
    const auto ext = [&] (uint32_t op, uint32_t a)
    {
        const auto result = id();
        emit (body, OpExtInst, { f32, result, glsl, op, a });
        return result;
    };
    emit (body, OpFunction, { voidType, main, FunctionControlMaskNone, function });
    const auto entryLabel = id();
    emit (body, OpLabel, { entryLabel });
    if (equation || typed)
        emit (body, OpVariable, { registerPtr, registers, StorageClassFunction });
    if (differentiate || recurrent)
        emit (body, OpVariable, { registerPtr, tangent, StorageClassFunction });
    const auto xyz = unary (OpLoad, vec3u, globalId);
    auto sampleIndex = binary (OpCompositeExtract, u32, xyz, 0);
    const auto candidate = binary (OpCompositeExtract, u32, xyz, 1);
    const auto add = [&] (uint32_t a, uint32_t b) { return binary (OpIAdd, u32, a, b); };
    const auto mul = [&] (uint32_t a, uint32_t b) { return binary (OpIMul, u32, a, b); };
    const auto fadd = [&] (uint32_t a, uint32_t b) { return binary (OpFAdd, f32, a, b); };
    const auto fsub = [&] (uint32_t a, uint32_t b) { return binary (OpFSub, f32, a, b); };
    const auto fmul = [&] (uint32_t a, uint32_t b) { return binary (OpFMul, f32, a, b); };
    const auto fdiv = [&] (uint32_t a, uint32_t b) { return binary (OpFDiv, f32, a, b); };
    const auto select = [&] (uint32_t condition, uint32_t yes, uint32_t no)
    {
        const auto result = id();
        emit (body, OpSelect, { f32, result, condition, yes, no });
        return result;
    };
    const auto load = [&] (uint32_t index) { return unary (OpBitcast, f32, word (index)); };
    const auto store = [&] (uint32_t index, uint32_t value)
    {
        emit (body, OpStore, { address (index), unary (OpBitcast, u32, value) });
    };
    if (kernel == Kernel::mutatorInference || kernel == Kernel::mutatorGradient)
    {
        // 417 weights followed by 256 rows of 24 features; one invocation per row.
        const bool grad = kernel == Kernel::mutatorGradient;
        uint32_t hidden[16]{};
        auto z = load(integer(416));
        auto base = add(integer(417), mul(sampleIndex, integer(24)));
        for (uint32_t j=0;j<16;++j) {
            auto a=load(integer(384+j));
            for(uint32_t k=0;k<24;++k)
                a=fadd(a,fmul(load(integer(j*24+k)),load(add(base,integer(k)))));
            hidden[j]=ext(GLSLstd450Tanh,a);
            z=fadd(z,fmul(load(integer(400+j)),hidden[j]));
        }
        const auto pred=fdiv(real(1),fadd(real(1),ext(GLSLstd450Exp,fsub(real(0),z))));
        if (!grad) store(add(integer(417+samples*24),sampleIndex),pred);
        else {
            auto delta=fmul(fsub(pred,load(add(integer(417+samples*24),sampleIndex))),fmul(pred,fsub(real(1),pred)));
            auto dest=add(integer(417+samples*25),mul(sampleIndex,integer(417)));
            for(uint32_t j=0;j<16;++j){
                auto g=fmul(fmul(delta,load(integer(400+j))),fsub(real(1),fmul(hidden[j],hidden[j])));
                for(uint32_t k=0;k<24;++k)store(add(dest,integer(j*24+k)),fmul(g,load(add(base,integer(k)))));
                store(add(dest,integer(384+j)),g);
                store(add(dest,integer(400+j)),fmul(delta,hidden[j]));
            }
            store(add(dest,integer(416)),delta);
        }
    }
    else if (kernel == Kernel::neuralGradient || kernel == Kernel::neuralInference)
    {
        const bool gradient = kernel == Kernel::neuralGradient;
        const uint32_t width = gradient ? neuralOutput : 1;
        const auto start = add (integer (neuralHeader), mul (sampleIndex, integer (neuralInput)));
        const auto x = load (start);
        const auto delay = load (add (start, integer (1)));
        const auto baselineError = load (add (start, integer (2)));
        const auto periodic = binary (OpINotEqual, boolean, word (integer (0)), integer (0));
        const auto choose = [&] (uint32_t periodicValue, uint32_t ordinaryValue)
        {
            const auto selected = id();
            emit (body, OpSelect, { f32, selected, periodic, periodicValue, ordinaryValue });
            return selected;
        };
        uint32_t partials[16] {};
        auto y = real (0);
        for (uint32_t j = 0; j < 4; ++j)
        {
            const auto w = [&, j] (uint32_t k) { return load (integer (1 + j * 4 + k)); };
            const auto z = fadd (fadd (fmul (w (0), x), fmul (w (1), delay)), w (2));
            const auto activation = choose (ext (GLSLstd450Sin, z), ext (GLSLstd450Tanh, z));
            const auto amplitude = w (3);
            y = fadd (y, fmul (amplitude, activation));
            if (gradient)
            {
                const auto derivative = choose (ext (GLSLstd450Cos, z), fsub (real (1), fmul (activation, activation)));
                const auto chain = fmul (amplitude, derivative);
                partials[j * 4] = fmul (chain, x);
                partials[j * 4 + 1] = fmul (chain, delay);
                partials[j * 4 + 2] = chain;
                partials[j * 4 + 3] = activation;
            }
        }
        const auto out = add (integer (neuralHeader + samples * neuralInput), mul (sampleIndex, integer (width)));
        store (out, y);
        if (gradient)
        {
            const auto error = fadd (baselineError, y);
            for (uint32_t i = 0; i < 16; ++i)
                store (add (out, integer (1 + i)), fmul (error, partials[i]));
        }
    }
    else if (typed)
    {
        const auto record = add (integer (1 + samples), mul (candidate, integer (typedRecord)));
        const auto init = id(), loop = id(), process = id(), advance = id(), end = id(), exit = id(), next = id();
        if (recurrent)
        {
            const auto firstLane = binary (OpIEqual, boolean, sampleIndex, integer (0));
            emit (body, OpSelectionMerge, { exit, SelectionControlMaskNone });
            // The first X lane owns the entire candidate timeline.
            // Its state remains private until the dispatch ends.
            emit (body, OpBranchConditional, { firstLane, init, exit });
            emit (body, OpLabel, { init });
            for (uint32_t j = 0; j < typedNodes; ++j)
                emit (body, OpStore, { reg (integer (j), tangent), load (add (record, integer (4 + 5 * j))) });
            emit (body, OpBranch, { loop });
            emit (body, OpLabel, { loop });
            sampleIndex = id();
            emit (body, OpPhi, { u32, sampleIndex, integer (0), init, next, advance });
            const auto running = binary (OpULessThan, boolean, sampleIndex, integer (samples));
            emit (body, OpLoopMerge, { end, advance, LoopControlMaskNone });
            emit (body, OpBranchConditional, { running, process, end });
            emit (body, OpLabel, { process });
        }
        for (uint32_t p = 0; p < typedInputs; ++p)
            emit (body, OpStore, { reg (integer (p)), load (add (integer (1), binary (OpUMod, u32, add (sampleIndex, integer (19 * p)), integer (samples)))) });
        for (uint32_t j = 0; j < typedNodes; ++j)
        {
            const auto base = add (record, integer (1 + 5 * j));
            const auto op = word (base);
            const auto a = unary (OpLoad, f32, reg (word (add (base, integer (1)))));
            const auto b = unary (OpLoad, f32, reg (word (add (base, integer (2)))));
            const auto lo = load (add (base, integer (3))), hi = load (add (base, integer (4)));
            const auto clamp = [&](uint32_t x, uint32_t l, uint32_t h) { const auto r = id(); emit (body, OpExtInst, { f32, r, glsl, GLSLstd450FClamp, x, l, h }); return r; };
            const auto fold = fmul (fadd (a, real (1)), real (0.25f));
            const uint32_t values[] { fadd(a,b), fsub(a,b), fmul(a,b), ext(GLSLstd450Tanh,a), ext(GLSLstd450Sin,a), ext(GLSLstd450FAbs,a),
                fdiv(fmul(a,b),fadd(real(0.25f),fmul(b,b))), ext(GLSLstd450Log,fadd(real(1),ext(GLSLstd450FAbs,a))),
                fsub(ext(GLSLstd450Exp,clamp(a,real(-4),real(4))),real(1)),
                fsub(real(1),fmul(real(4),ext(GLSLstd450FAbs,fsub(fsub(fold,ext(GLSLstd450Floor,fold)),real(0.5f))))),
                fsub(a,ext(GLSLstd450Floor,a)), ext(GLSLstd450Sin,fmul(real(6.283185307179586f),a)), lo, clamp(a,lo,hi) };
            auto value = values[0];
            for (uint32_t k = 1; k < 14; ++k) value = select(binary(OpIEqual,boolean,op,integer(k)),values[k],value);
            if (recurrent)
                value = select (binary (OpIEqual, boolean, op, integer (14)),
                    unary (OpLoad, f32, reg (integer (j), tangent)), value);
            emit (body, OpStore, { reg (integer (typedInputs+j)), value });
        }
        const auto out = add (add(integer(1+samples),mul(word(integer(0)),integer(typedRecord))),add(mul(candidate,integer(samples)),sampleIndex));
        store(out,unary(OpLoad,f32,reg(word(record))));
        if (recurrent)
        {
            for (uint32_t j = 0; j < typedNodes; ++j)
            {
                const auto base = add (record, integer (1 + 5 * j));
                const auto history = binary (OpIEqual, boolean, word (base), integer (14));
                const auto update = unary (OpLoad, f32, reg (word (add (base, integer (4)))));
                emit (body, OpStore, { reg (integer (j), tangent), select (history, update, real (0)) });
            }
            emit (body, OpBranch, { advance });
            emit (body, OpLabel, { advance });
            emit (body, OpIAdd, { u32, next, sampleIndex, integer (1) });
            emit (body, OpBranch, { loop });
            emit (body, OpLabel, { end });
            emit (body, OpBranch, { exit });
            emit (body, OpLabel, { exit });
        }
    }
    else if (kernel == Kernel::fftStage || kernel == Kernel::panelFFT)
    {
        const auto fftSize = kernel == Kernel::panelFFT ? panelBins : samples;
        // Header: butterfly half-width. Then bit-ordered complex values and
        // a per-stage twiddle table. Each invocation writes one complex bin.
        const auto half = word (integer (0));
        const auto butterflyLength = mul (half, integer (2));
        const auto within = binary (OpUMod, u32, sampleIndex, butterflyLength);
        const auto j = binary (OpUMod, u32, within, half);
        const auto a = add (binary (OpISub, u32, sampleIndex, within), j);
        const auto b = add (a, half);
        const auto ar = add (integer (1), mul (a, integer (2)));
        const auto br = add (integer (1), mul (b, integer (2)));
        const auto wr = add (integer (1 + fftSize * 2), mul (j, integer (2)));
        const auto r = load (br), i = load (add (br, integer (1)));
        const auto c = load (wr), s = load (add (wr, integer (1)));
        const auto upper = binary (OpUGreaterThanEqual, boolean, within, half);
        const auto sign = id();
        emit (body, OpSelect, { f32, sign, upper, real (-1), real (1) });
        const auto out = add (add (integer (1 + fftSize * 2), mul (half, integer (2))), mul (sampleIndex, integer (2)));
        store (out, fadd (load (ar), fmul (sign, fsub (fmul (r, c), fmul (i, s)))));
        store (add (out, integer (1)), fadd (load (add (ar, integer (1))), fmul (sign, fadd (fmul (r, s), fmul (i, c)))));
    }
    else
    {
    const auto firstRecord = integer (1 + samples);
    const auto record = add (firstRecord, mul (candidate, integer (recordWords)));
    const auto inputWord = word (add (sampleIndex, integer (1)));
    const auto driven = fmul (unary (OpBitcast, f32, inputWord), load (add (record, integer (recordWords - 1))));
    const auto x = id();
    emit (body, OpExtInst, { f32, x, glsl, GLSLstd450FClamp, driven, real (-1), real (1) });
    emit (body, OpStore, { reg (integer (0)), x });
    emit (body, OpStore, { reg (integer (1)), real (0) });
    emit (body, OpStore, { reg (integer (2)), real (0.5f) });
    emit (body, OpStore, { reg (integer (3)), real (-0.5f) });
    if (differentiate)
    {
        const auto interior = binary (OpFOrdLessThan, boolean, ext (GLSLstd450FAbs, driven), real (1));
        emit (body, OpStore, { reg (integer (0), tangent), select (interior, unary (OpBitcast, f32, inputWord), real (0)) });
        for (uint32_t j = 1; j < 4; ++j) emit (body, OpStore, { reg (integer (j), tangent), real (0) });
    }
    for (uint32_t i = 0; i < genes; ++i)
    {
        const auto opcode = word (add (record, integer (2 + 5 * i)));
        const auto ia = word (add (record, integer (3 + 5 * i)));
        const auto ib = word (add (record, integer (4 + 5 * i)));
        const auto wa = load (add (record, integer (5 + 5 * i)));
        const auto wb = load (add (record, integer (6 + 5 * i)));
        const auto a = fmul (unary (OpLoad, f32, reg (ia)), wa);
        const auto b = fmul (unary (OpLoad, f32, reg (ib)), wb);
        auto value = binary (OpFAdd, f32, a, b);
        const auto clamp = id();
        emit (body, OpExtInst, { f32, clamp, glsl, GLSLstd450FClamp, a, real (-4), real (4) });
        const auto foldInput = fmul (fadd (a, real (1)), real (0.25f));
        const uint32_t alternatives[] { fsub (a, b), fmul (a, b),
            ext (GLSLstd450Tanh, a), ext (GLSLstd450Sin, a), ext (GLSLstd450FAbs, a),
            binary (OpFDiv, f32, fmul (a, b), fadd (real (0.25f), fmul (b, b))),
            ext (GLSLstd450Log, fadd (real (1), ext (GLSLstd450FAbs, a))),
            fsub (ext (GLSLstd450Exp, clamp), real (1)),
            fsub (real (1), fmul (real (4), ext (GLSLstd450FAbs,
                fsub (fsub (foldInput, ext (GLSLstd450Floor, foldInput)), real (0.5f))))),
            fsub (a, ext (GLSLstd450Floor, a)), ext (GLSLstd450Sin, fmul (real (6.283185307179586f), a)) };
        for (uint32_t j = 0; j < equationOpcodes - 1; ++j)
        {
            const auto condition = binary (OpIEqual, boolean, opcode, integer (j + 1));
            const auto selected = id();
            emit (body, OpSelect, { f32, selected, condition, alternatives[j], value });
            value = selected;
        }
        emit (body, OpStore, { reg (integer (i + 4)), value });
        if (differentiate)
        {
            const auto da = fmul (unary (OpLoad, f32, reg (ia, tangent)), wa);
            const auto db = fmul (unary (OpLoad, f32, reg (ib, tangent)), wb);
            const auto tanh = alternatives[2];
            const auto absA = ext (GLSLstd450FAbs, a);
            const auto signA = ext (GLSLstd450FSign, a);
            const auto square = fmul (b, b), den = fadd (real (0.25f), square);
            const auto foldPhase = fsub (foldInput, ext (GLSLstd450Floor, foldInput));
            const auto atZero = [&](uint32_t z) { return binary (OpFOrdEqual, boolean, z, real (0)); };
            const uint32_t slopes[] {
                fsub (da, db), fadd (fmul (da, b), fmul (a, db)),
                fmul (fsub (real (1), fmul (tanh, tanh)), da), fmul (ext (GLSLstd450Cos, a), da), fmul (signA, da),
                fadd (fdiv (fmul (da, b), den), fdiv (fmul (fmul (a, fsub (real (0.25f), square)), db), fmul (den, den))),
                fdiv (fmul (signA, da), fadd (real (1), absA)),
                select (binary (OpFOrdLessThan, boolean, absA, real (4)), fmul (fadd (alternatives[7], real (1)), da), real (0)),
                select (atZero (foldPhase), real (0), fmul (fmul (real (-1), ext (GLSLstd450FSign, fsub (foldPhase, real (0.5f)))), da)),
                select (atZero (alternatives[9]), real (0), da),
                fmul (fmul (real (6.283185307179586f), ext (GLSLstd450Cos, fmul (real (6.283185307179586f), a))), da) };
            auto slope = fadd (da, db);
            for (uint32_t j = 0; j < equationOpcodes - 1; ++j)
                slope = select (binary (OpIEqual, boolean, opcode, integer (j + 1)), slopes[j], slope);
            emit (body, OpStore, { reg (integer (i + 4), tangent), slope });
        }
    }
    const auto scale = unary (OpBitcast, f32, word (record));
    const auto outputReg = word (add (record, integer (1)));
    const auto unscaled = unary (OpLoad, f32, reg (outputReg));
    const auto result = fmul (scale, unscaled);
    const auto clamped = id();
    emit (body, OpExtInst, { f32, clamped, glsl, GLSLstd450FClamp, result, real (-1), real (1) });
    const auto outputBase = add (firstRecord, mul (word (integer (0)), integer (recordWords)));
    const auto row = add (mul (candidate, integer (samples)), sampleIndex);
    const auto output = add (outputBase, differentiate ? mul (row, integer (3)) : row);
    store (output, clamped);
    if (differentiate)
    {
        const auto interior = binary (OpFOrdLessThan, boolean, ext (GLSLstd450FAbs, result), real (1));
        store (add (output, integer (1)), select (interior, unscaled, real (0)));
        store (add (output, integer (2)), select (interior, fmul (scale, unary (OpLoad, f32, reg (outputReg, tangent))), real (0)));
    }
    }
    emit (body, OpReturn, {});
    emit (body, OpFunctionEnd, {});
    Words code { MagicNumber, 0x00010000, 0, bound, 0 };
    for (const auto* section : { &preamble, &entry, &annotations, &types, &declarations, &body })
        code.insert (code.end(), section->begin(), section->end());
    return code;
}
}
