#include "goldsrc/hook_x86.hpp"

#include <cstring>

namespace hook {

namespace {
bool IsPrefixByte(uint8_t b) noexcept {
    return b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
           b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x64 || b == 0x65;
}

size_t ReadableWindowBytes(const void* addr, size_t maxBytes) noexcept {
    uintptr_t p = reinterpret_cast<uintptr_t>(addr);
    if (p < 0x10000) return 0;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return 0;
    constexpr DWORD kReadMask = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & kReadMask) == 0 || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return 0;
    uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (p >= regionEnd) return 0;
    return std::min(maxBytes, static_cast<size_t>(regionEnd - p));
}
} // namespace

size_t InsnLen32(std::span<const uint8_t> code) {
    if (code.empty()) return 0;
    size_t idx = 0;
    uint8_t op = code[idx];
    bool has66 = false;
    bool has67 = false;
    while (IsPrefixByte(op)) {
        if (op == 0x66) has66 = true;
        if (op == 0x67) has67 = true;
        ++idx;
        if (idx >= code.size()) return 0;
        op = code[idx];
    }
    const size_t immSize = has66 ? 2 : 4;
    const size_t addrSize = has67 ? 2 : 4;
    const size_t afterOp = idx + 1;

    // Single-byte push/pop/inc/dec/nop/ret/flags/leave
    if ((op >= 0x50 && op <= 0x5F) || op == 0x60 || op == 0x61 ||
        op == 0x90 || op == 0x9C || op == 0x9D || op == 0xC3 || op == 0xC9 || op == 0xCB || op == 0xCC) {
        return afterOp;
    }
    // 1-byte immediate / rel8: push imm8, rel8 jmp/jcc/loop, ALU al,imm8, test al,imm8, mov r8,imm8
    if (op == 0x6A || op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3) ||
        op == 0x04 || op == 0x0C || op == 0x14 || op == 0x1C || op == 0x24 || op == 0x2C ||
        op == 0x34 || op == 0x3C || op == 0xA8 || (op >= 0xB0 && op <= 0xB7)) {
        return (afterOp + 1 <= code.size()) ? (afterOp + 1) : 0;
    }
    // ret imm16 (C2 / CA)
    if (op == 0xC2 || op == 0xCA) {
        return (afterOp + 2 <= code.size()) ? (afterOp + 2) : 0;
    }
    // moffs (A0..A3) respects 0x67 address-size override
    if (op >= 0xA0 && op <= 0xA3) {
        return (afterOp + addrSize <= code.size()) ? (afterOp + addrSize) : 0;
    }
    // call/jmp rel (E8/E9) respects 0x66 operand-size override
    if (op == 0xE8 || op == 0xE9) {
        return (afterOp + immSize <= code.size()) ? (afterOp + immSize) : 0;
    }
    // push imm, mov reg, imm, ALU eax, imm, test eax, imm (respecting 0x66 -> imm16)
    if (op == 0x68 || (op >= 0xB8 && op <= 0xBF) ||
        op == 0x05 || op == 0x0D || op == 0x15 || op == 0x1D || op == 0x25 || op == 0x2D ||
        op == 0x35 || op == 0x3D || op == 0xA9) {
        return (afterOp + immSize <= code.size()) ? (afterOp + immSize) : 0;
    }

    auto modrm_len = [&](size_t mIdx, size_t imm_bytes) -> size_t {
        if (mIdx >= code.size()) return 0;
        uint8_t mod = (code[mIdx] >> 6) & 3;
        uint8_t rm  = code[mIdx] & 7;
        size_t extra = 1; // ModRM byte
        if (has67) {
            if (mod == 0 && rm == 6) extra += 2;
            else if (mod == 1) extra += 1;
            else if (mod == 2) extra += 2;
        } else {
            if (mod != 3 && rm == 4) { // SIB
                if (mIdx + 1 >= code.size()) return 0;
                uint8_t sib = code[mIdx + 1];
                extra++;
                if (mod == 0 && (sib & 7) == 5) extra += 4;
            }
            if (mod == 0 && rm == 5) extra += 4;
            else if (mod == 1) extra += 1;
            else if (mod == 2) extra += 4;
        }
        size_t total = mIdx + extra + imm_bytes;
        return (total <= code.size()) ? total : 0;
    };

    if ((op >= 0x88 && op <= 0x8B) || op == 0x8D ||
        op == 0x33 || op == 0x31 || op == 0x3B || op == 0x39 ||
        op == 0x2B || op == 0x29 || op == 0x03 || op == 0x01 ||
        op == 0x0B || op == 0x09 || op == 0x23 || op == 0x21 ||
        op == 0x84 || op == 0x85 || (op >= 0xD0 && op <= 0xD3) ||
        op == 0xFE || op == 0xFF) {
        return modrm_len(afterOp, 0);
    }
    if (op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6 || op == 0x6B) {
        return modrm_len(afterOp, 1);
    }
    if (op == 0x81 || op == 0xC7 || op == 0x69) {
        return modrm_len(afterOp, immSize);
    }
    if (op == 0xF6 || op == 0xF7) {
        if (afterOp >= code.size()) return 0;
        uint8_t reg = (code[afterOp] >> 3) & 7;
        size_t fImm = (reg == 0 || reg == 1) ? ((op == 0xF6) ? 1 : immSize) : 0;
        return modrm_len(afterOp, fImm);
    }
    if (op == 0x0F) {
        if (afterOp >= code.size()) return 0;
        uint8_t op2 = code[afterOp];
        const size_t afterOp2 = afterOp + 1;
        if (op2 >= 0x80 && op2 <= 0x8F) {
            return (afterOp2 + immSize <= code.size()) ? (afterOp2 + immSize) : 0;
        }
        if (op2 == 0x05 || op2 == 0x07 || op2 == 0x0B || op2 == 0x31 || op2 == 0x32 ||
            op2 == 0x33 || op2 == 0x77 || op2 == 0xA0 || op2 == 0xA1 || op2 == 0xA2 ||
            op2 == 0xA8 || op2 == 0xA9 || (op2 >= 0xC8 && op2 <= 0xCF)) {
            return afterOp2;
        }
        if (op2 == 0x38) {
            if (afterOp2 >= code.size()) return 0;
            return modrm_len(afterOp2 + 1, 0);
        }
        if (op2 == 0x3A) {
            if (afterOp2 >= code.size()) return 0;
            return modrm_len(afterOp2 + 1, 1);
        }
        if (op2 == 0xBA || (op2 >= 0x70 && op2 <= 0x73) || op2 == 0xC2 ||
            (op2 >= 0xC4 && op2 <= 0xC6) || op2 == 0xA4 || op2 == 0xAC) {
            return modrm_len(afterOp2, 1);
        }
        return modrm_len(afterOp2, 0);
    }
    return 0; // unknown
}

void* InstallInlineHook(void* target, void* detour, std::atomic<void*>* publishOrig) {
    if (!target || !detour) return nullptr;
    uint8_t* src = static_cast<uint8_t*>(target);
    size_t winSize = ReadableWindowBytes(src, 32);
    if (winSize < 8) return nullptr;
    std::span<const uint8_t> codeWindow{src, winSize};

    // Idempotency guard: refuse to double-hook if src already jumps to detour.
    if (src[0] == 0xE9) {
        int32_t existingDisp = ReadUnaligned<int32_t>(codeWindow.subspan(1, 4));
        uintptr_t existingTarget = reinterpret_cast<uintptr_t>(src + 5) + static_cast<uintptr_t>(existingDisp);
        if (existingTarget == reinterpret_cast<uintptr_t>(detour)) {
            return publishOrig ? publishOrig->load(std::memory_order_acquire) : nullptr;
        }
    }

    size_t stolen = 0;
    while (stolen < 5) {
        size_t ilen = InsnLen32(codeWindow.subspan(stolen));
        if (ilen == 0) return nullptr;
        // Reject short-function overrun across return/padding terminators.
        size_t opIdx = stolen;
        while (opIdx < stolen + ilen && IsPrefixByte(src[opIdx])) ++opIdx;
        if (opIdx < stolen + ilen) {
            uint8_t op = src[opIdx];
            if (op == 0xC3 || op == 0xC2 || op == 0xCB || op == 0xCA || op == 0xCC) {
                return nullptr;
            }
        }
        stolen += ilen;
    }

    uint8_t* tramp = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, stolen + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return nullptr;

    std::memcpy(tramp, src, stolen);

    // Relocate any rel32 CALL/JMP/Jcc inside the stolen prologue; reject short rel8 or rel16 branches.
    size_t pos = 0;
    while (pos < stolen) {
        size_t ilen = InsnLen32(codeWindow.subspan(pos));
        if (ilen == 0) {
            VirtualFree(tramp, 0, MEM_RELEASE);
            return nullptr;
        }
        bool has66 = false;
        size_t opIdx = pos;
        while (opIdx < pos + ilen && IsPrefixByte(src[opIdx])) {
            if (src[opIdx] == 0x66) has66 = true;
            ++opIdx;
        }
        if (opIdx < pos + ilen) {
            uint8_t op = src[opIdx];
            if (op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3)) {
                VirtualFree(tramp, 0, MEM_RELEASE);
                return nullptr;
            }
            size_t dispOff = 0;
            if ((op == 0xE8 || op == 0xE9) && !has66 && opIdx + 5 <= pos + ilen) {
                dispOff = opIdx + 1;
            } else if (op == 0x0F && !has66 && opIdx + 1 < pos + ilen &&
                       src[opIdx + 1] >= 0x80 && src[opIdx + 1] <= 0x8F &&
                       opIdx + 6 <= pos + ilen) {
                dispOff = opIdx + 2;
            } else if ((op == 0xE8 || op == 0xE9) && has66) {
                VirtualFree(tramp, 0, MEM_RELEASE);
                return nullptr;
            }
            if (dispOff != 0) {
                int32_t orig_disp = ReadUnaligned<int32_t>(codeWindow.subspan(dispOff, 4));
                uintptr_t orig_target = reinterpret_cast<uintptr_t>(src + dispOff + 4) + static_cast<uintptr_t>(orig_disp);
                int32_t new_disp = static_cast<int32_t>(orig_target - reinterpret_cast<uintptr_t>(tramp + dispOff + 4));
                std::memcpy(tramp + dispOff, &new_disp, 4);
            }
        }
        pos += ilen;
    }

    tramp[stolen] = 0xE9;
    int32_t back_disp = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(src + stolen) - reinterpret_cast<uintptr_t>(tramp + stolen + 5));
    std::memcpy(tramp + stolen + 1, &back_disp, 4);
    FlushInstructionCache(GetCurrentProcess(), tramp, stolen + 5);

    // Publish trampoline BEFORE activating the live detour so concurrent threads never see null orig*.
    if (publishOrig) {
        publishOrig->store(tramp, std::memory_order_release);
    }

    DWORD oldProt = 0;
    const size_t patchLen = std::max<size_t>(stolen, 8);
    if (!VirtualProtect(src, patchLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        if (publishOrig) publishOrig->store(nullptr, std::memory_order_release);
        VirtualFree(tramp, 0, MEM_RELEASE);
        return nullptr;
    }

    // Prepare 8-byte atomic patch (JMP rel32 + up to 3 trailing NOPs or preserved bytes).
    uint8_t orig8[8]{};
    uint8_t patch8[8]{};
    std::memcpy(orig8, src, 8);
    std::memcpy(patch8, orig8, 8);
    patch8[0] = 0xE9;
    int32_t hook_disp = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(detour) - reinterpret_cast<uintptr_t>(src + 5));
    std::memcpy(patch8 + 1, &hook_disp, 4);
    for (size_t i = 5; i < std::min<size_t>(stolen, 8); ++i) patch8[i] = 0x90;

    LONG64 expected64 = 0;
    LONG64 desired64 = 0;
    std::memcpy(&expected64, orig8, 8);
    std::memcpy(&desired64, patch8, 8);
    InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(src), desired64, expected64);
    for (size_t i = 8; i < stolen; ++i) src[i] = 0x90;

    VirtualProtect(src, patchLen, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), src, patchLen);
    return tramp;
}

void* FindFunctionByStringXref(HMODULE mod, std::string_view needle) {
    if (!mod || needle.empty()) return nullptr;
    auto base = reinterpret_cast<const uint8_t*>(mod);
    if (ReadableWindowBytes(base, sizeof(IMAGE_DOS_HEADER)) < sizeof(IMAGE_DOS_HEADER)) return nullptr;
    auto dos  = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    if (dos->e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)) || dos->e_lfanew > 0x100000) return nullptr;
    if (ReadableWindowBytes(base + dos->e_lfanew, sizeof(IMAGE_NT_HEADERS)) < sizeof(IMAGE_NT_HEADERS)) return nullptr;
    auto nt   = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    const uint32_t imgSize = nt->OptionalHeader.SizeOfImage;
    std::span<const IMAGE_SECTION_HEADER> secs{IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections};
    auto needleBytes = std::as_bytes(std::span{needle.data(), needle.size()});

    auto safeSecSize = [imgSize](const IMAGE_SECTION_HEADER& sec) -> uint32_t {
        if (!(sec.Characteristics & IMAGE_SCN_MEM_READ)) return 0;
        if (sec.Characteristics & IMAGE_SCN_MEM_DISCARDABLE) return 0;
        if (sec.VirtualAddress >= imgSize) return 0;
        uint32_t maxImg = imgSize - sec.VirtualAddress;
        uint32_t vSize = sec.Misc.VirtualSize;
        if (sec.SizeOfRawData > 0) vSize = std::min<uint32_t>(vSize, sec.SizeOfRawData);
        return std::min(vSize, maxImg);
    };

    auto findFuncForAddr = [&](const uint8_t* strAddr) -> void* {
        uint32_t targetVA = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(strAddr));
        for (const auto& sec : secs) {
            if (!(sec.Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
            uint32_t cSize = safeSecSize(sec);
            if (cSize < 5) continue;
            std::span<const uint8_t> codeSec{base + sec.VirtualAddress, cSize};
            for (size_t off = 1; off + 4 <= codeSec.size(); ++off) {
                uint8_t prevOp = codeSec[off - 1];
                bool validImmOp = (prevOp == 0x68 || (prevOp >= 0xB8 && prevOp <= 0xBF) || prevOp == 0xC7);
                if (!validImmOp) continue;
                if (ReadUnaligned<uint32_t>(codeSec.subspan(off, 4)) == targetVA) {
                    size_t backLimit = (off > 0x400) ? (off - 0x400) : 0;
                    for (size_t k = off; ; --k) {
                        if (k + 2 < codeSec.size() &&
                            codeSec[k] == 0x55 && codeSec[k + 1] == 0x8B && codeSec[k + 2] == 0xEC) {
                            if (k == 0 || codeSec[k - 1] == 0xCC || codeSec[k - 1] == 0x90 || codeSec[k - 1] == 0xC3) {
                                return const_cast<uint8_t*>(codeSec.data() + k);
                            }
                        }
                        // Stop if we cross a multi-byte int3 padding gap without hitting 55 8B EC.
                        if (k >= 2 && k + 2 < off && codeSec[k] == 0xCC && codeSec[k - 1] == 0xCC) {
                            break;
                        }
                        if (k <= backLimit) break;
                    }
                }
            }
        }
        return nullptr;
    };

    for (const auto& sec : secs) {
        uint32_t sSize = safeSecSize(sec);
        if (sSize < needle.size()) continue;
        std::span<const uint8_t> secSpan{base + sec.VirtualAddress, sSize};
        auto cur = secSpan.begin();
        while (cur < secSpan.end()) {
            auto it = std::search(cur, secSpan.end(),
                                  reinterpret_cast<const uint8_t*>(needleBytes.data()),
                                  reinterpret_cast<const uint8_t*>(needleBytes.data()) + needleBytes.size());
            if (it == secSpan.end()) break;
            // Prefer string starts (preceded by NUL or section start).
            bool atStrStart = (it == secSpan.begin()) || (*(it - 1) == 0);
            if (atStrStart) {
                if (void* fn = findFuncForAddr(&(*it))) return fn;
            }
            cur = it + 1;
        }
    }
    return nullptr;
}

} // namespace hook
