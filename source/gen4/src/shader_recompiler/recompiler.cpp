// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdlib>
#include "shader_recompiler/frontend/control_flow_graph.h"
#include "shader_recompiler/frontend/decode.h"
#include "shader_recompiler/frontend/structured_control_flow.h"
#include "shader_recompiler/ir/passes/ir_passes.h"
#include "shader_recompiler/ir/post_order.h"
#include "shader_recompiler/profile.h"
#include "shader_recompiler/recompiler.h"

namespace Shader {

IR::BlockList GenerateBlocks(const IR::AbstractSyntaxList& syntax_list) {
    size_t num_syntax_blocks{};
    for (const auto& [_, type] : syntax_list) {
        if (type == IR::AbstractSyntaxNode::Type::Block) {
            ++num_syntax_blocks;
        }
    }
    IR::BlockList blocks{};
    blocks.reserve(num_syntax_blocks);
    for (const auto& [data, type] : syntax_list) {
        if (type == IR::AbstractSyntaxNode::Type::Block) {
            blocks.push_back(data.block);
        }
    }
    return blocks;
}

namespace {
/// Fragment shaders take ddx/ddy on GCN as two DS_SWIZZLE quad reads and a subtract:
/// v(lane 1) - v(lane 0). Tile GPUs run quad broadcasts far slower than their derivative
/// units, so FPSub(bitcast(quad(v, a)), bitcast(quad(v, b))) of a float v becomes
/// +/-dFdx(v) or +/-dFdy(v). Lanes: 0 (x0,y0), 1 (x1,y0), 2 (x0,y1), 3 (x1,y1).
/// LUMEN_QUAD_DERIVATIVES=0 turns it off.
void QuadDerivativePass(IR::Program& program) {
    static const bool enabled = [] {
        const char* value = std::getenv("LUMEN_QUAD_DERIVATIVES");
        return value == nullptr || value[0] != '0';
    }();
    if (!enabled || program.info.stage != Stage::Fragment) {
        return;
    }
    // Returns the float behind bitcast(quad(bitcast(f), lane)) and the lane, if it matches.
    const auto quad_read = [](const IR::Value& value, IR::Value& source, u32& lane) {
        if (value.IsImmediate()) {
            return false;
        }
        const IR::Inst* cast = value.InstRecursive();
        if (cast->GetOpcode() != IR::Opcode::BitCastF32U32 || cast->Arg(0).IsImmediate()) {
            return false;
        }
        const IR::Inst* quad = cast->Arg(0).InstRecursive();
        if (quad->GetOpcode() != IR::Opcode::QuadShuffle || !quad->Arg(1).IsImmediate() ||
            quad->Arg(0).IsImmediate()) {
            return false;
        }
        const IR::Inst* bits = quad->Arg(0).InstRecursive();
        if (bits->GetOpcode() != IR::Opcode::BitCastU32F32) {
            return false;
        }
        source = bits->Arg(0);
        lane = quad->Arg(1).U32() & 3;
        return true;
    };
    for (IR::Block* block : program.blocks) {
        for (IR::Inst& inst : block->Instructions()) {
            if (inst.GetOpcode() != IR::Opcode::FPSub32) {
                continue;
            }
            IR::Value fa, fb;
            u32 la = 0, lb = 0;
            if (!quad_read(inst.Arg(0), fa, la) || !quad_read(inst.Arg(1), fb, lb)) {
                continue;
            }
            if (fa.IsImmediate() || fb.IsImmediate() ||
                fa.InstRecursive() != fb.InstRecursive()) {
                continue;
            }
            IR::Opcode op;
            float sign;
            if ((la == 1 && lb == 0) || (la == 3 && lb == 2)) {
                op = IR::Opcode::FPQuadDerivX32, sign = 1.f;
            } else if ((la == 0 && lb == 1) || (la == 2 && lb == 3)) {
                op = IR::Opcode::FPQuadDerivX32, sign = -1.f;
            } else if ((la == 2 && lb == 0) || (la == 3 && lb == 1)) {
                op = IR::Opcode::FPQuadDerivY32, sign = 1.f;
            } else if ((la == 0 && lb == 2) || (la == 1 && lb == 3)) {
                op = IR::Opcode::FPQuadDerivY32, sign = -1.f;
            } else {
                continue;
            }
            inst.ClearArgs();
            inst.ReplaceOpcode(op);
            inst.SetArg(0, fa);
            inst.SetArg(1, IR::Value{sign});
        }
    }
}
} // namespace

IR::Program TranslateProgram(const std::span<const u32>& code, Pools& pools, Info& info,
                             RuntimeInfo& runtime_info, const Profile& profile) {
    // Ensure first instruction is expected.
    constexpr u32 token_mov_vcchi = 0xBEEB03FF;
    if (code[0] != token_mov_vcchi) {
        LOG_WARNING(Render_Recompiler, "First instruction is not s_mov_b32 vcc_hi, #imm");
    }

    Gcn::GcnCodeSlice slice(code.data(), code.data() + code.size());
    Gcn::GcnDecodeContext decoder;

    // Decode and save instructions
    IR::Program program{info};
    program.ins_list.reserve(code.size());
    while (!slice.atEnd()) {
        program.ins_list.emplace_back(decoder.decodeInstruction(slice));
    }

    // Clear any previous pooled data.
    pools.ReleaseContents();

    // Create control flow graph
    Common::ObjectPool<Gcn::Block> gcn_block_pool{64};
    Gcn::CFG cfg{gcn_block_pool, program.ins_list};

    // Structurize control flow graph and create program.
    program.syntax_list =
        Shader::Gcn::BuildASL(pools.inst_pool, pools.block_pool, cfg, info, runtime_info, profile);
    program.blocks = GenerateBlocks(program.syntax_list);
    program.post_order_blocks = Shader::IR::PostOrder(program.syntax_list.front());

    // On NVIDIA GPUs HW interpolation of clip distance values seems broken, and we need to emulate
    // it with expensive discard in PS.
    Shader::InjectClipDistanceAttributes(program, runtime_info);

    // Run optimization passes
    if (!profile.support_float64) {
        Shader::Optimization::LowerFp64ToFp32(program);
    }
    Shader::Optimization::SsaRewritePass(program.post_order_blocks);
    Shader::Optimization::ConstantPropagationPass(program.post_order_blocks);
    Shader::Optimization::IdentityRemovalPass(program.blocks);
    if (info.l_stage == LogicalStage::TessellationControl) {
        Shader::Optimization::TessellationPreprocess(program, runtime_info);
        Shader::Optimization::HullShaderTransform(program, runtime_info);
    } else if (info.l_stage == LogicalStage::TessellationEval) {
        Shader::Optimization::TessellationPreprocess(program, runtime_info);
        Shader::Optimization::DomainShaderTransform(program, runtime_info);
    }
    Shader::Optimization::RingAccessElimination(program, runtime_info);
    Shader::Optimization::ReadLaneEliminationPass(program);
    auto resources = Shader::Optimization::ResourceDiscoverPass(program, profile);
    Shader::Optimization::FlattenExtendedUserdataPass(program, resources);
    Shader::Optimization::ResourcePatchingPass(program.info, resources, profile);
    Shader::Optimization::LowerBufferFormatToRaw(program);
    Shader::Optimization::SharedMemorySimplifyPass(program, profile);
    Shader::Optimization::SharedMemoryToStoragePass(program, runtime_info, profile);
    Shader::Optimization::SharedMemoryBarrierPass(program, runtime_info, profile);
    Shader::Optimization::IdentityRemovalPass(program.blocks);
    QuadDerivativePass(program);
    Shader::Optimization::DeadCodeEliminationPass(program);
    Shader::Optimization::ConstantPropagationPass(program.post_order_blocks);
    // Late resource/format lowering can leave producers dead only after folding.
    Shader::Optimization::DeadCodeEliminationPass(program);
    Shader::Optimization::CollectShaderInfoPass(program, profile);

    Shader::IR::DumpProgram(program, info);

    return program;
}

} // namespace Shader
