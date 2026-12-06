#include "goldsrc/hook_x86.hpp"

#include <cstring>

namespace hook {

size_t InsnLen32(std::span<const uint8_t> code) {
    if (code.empty()) return 0;
    size_t idx = 0;
    uint8_t op = code[idx];
    size_t len = 1;
    bool has66 = false;
    // Skip prefixes (66, 67, F0, F2, F3, 26, 2E, 36, 3E, 64, 65)
    while (op == 0x66 || op == 0x67 || op == 0xF0 || op == 0xF2 || op == 0xF3 ||
           op == 0x26 || op == 0x2E || op == 0x36 || op == 0x3E || op == 0x64 || op == 0x65) {
        if (op == 0x66) has66 = true;
        ++idx;
        if (idx >= code.size()) return 0;
        ++len;
        op = code[idx];
    }
    const size_t immSize = has66 ? 2 : 4;

    // Single-byte push/pop/inc/dec/nop/ret/flags/leave
    if ((op >= 0x50 && op <= 0x5F) || op == 0x60 || op == 0x61 ||
        op == 0x90 || op == 0x9C || op == 0x9D || op == 0xC3 || op == 0xC9 || op == 0xCC) {
        return len;
    }
    // 1-byte immediate / rel8: push imm8, rel8 jmp/jcc/loop, ALU al,imm8, test al,imm8, mov r8,imm8
    if (op == 0x6A || op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3) ||
        op == 0x04 || op == 0x0C || op == 0x14 || op == 0x1C || op == 0x24 || op == 0x2C ||
        op == 0x34 || op == 0x3C || op == 0xA8 || (op >= 0xB0 && op <= 0xB7)) {
        return (idx + 1 < code.size()) ? (len + 1) : 0;
    }
    // moffs32 (A0..A3) and rel32 call/jmp (E8/E9) are always 4 bytes in 32-bit mode
    if ((op >= 0xA0 && op <= 0xA3) || op == 0xE8 || op == 0xE9) {
        return (idx + 4 < code.size()) ? (len + 4) : 0;
    }
    // push imm, mov reg, imm, ALU eax, imm, test eax, imm (respecting 0x66 -> imm16)
    if (op == 0x68 || (op >= 0xB8 && op <= 0xBF) ||
        op == 0x05 || op == 0x0D || op == 0x15 || op == 0x1D || op == 0x25 || op == 0x2D ||
        op == 0x35 || op == 0x3D || op == 0xA9) {
        return (idx + immSize < code.size()) ? (len + immSize) : 0;
    }

    auto modrm_len = [&](size_t mIdx, size_t imm_bytes) -> size_t {
        if (mIdx >= code.size()) return 0;
        uint8_t mod = (code[mIdx] >> 6) & 3;
        uint8_t rm  = code[mIdx] & 7;
        size_t extra = 1; // ModRM byte
        if (mod != 3 && rm == 4) { // SIB
            if (mIdx + 1 >= code.size()) return 0;
            uint8_t sib = code[mIdx + 1];
            extra++;
            if (mod == 0 && (sib & 7) == 5) extra += 4;
        }
        if (mod == 0 && rm == 5) extra += 4;
        else if (mod == 1) extra += 1;
        else if (mod == 2) extra += 4;
        return (idx + extra + imm_bytes < code.size()) ? (len + extra + imm_bytes) : 0;
    };

    if ((op >= 0x88 && op <= 0x8B) || op == 0x8D ||
        op == 0x33 || op == 0x31 || op == 0x3B || op == 0x39 ||
        op == 0x2B || op == 0x29 || op == 0x03 || op == 0x01 ||
        op == 0x0B || op == 0x09 || op == 0x23 || op == 0x21 ||
        op == 0x84 || op == 0x85 || (op >= 0xD0 && op <= 0xD3) ||
        op == 0xFE || op == 0xFF) {
        return modrm_len(idx + 1, 0);
    }
    if (op == 0x80 || op == 0x82 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6 || op == 0x6B) {
        return modrm_len(idx + 1, 1);
    }
    if (op == 0x81 || op == 0xC7 || op == 0x69) {
        return modrm_len(idx + 1, immSize);
    }
    if (op == 0xF6 || op == 0xF7) {
        if (idx + 1 >= code.size()) return 0;
        uint8_t reg = (code[idx + 1] >> 3) & 7;
        size_t fImm = (reg == 0 || reg == 1) ? ((op == 0xF6) ? 1 : immSize) : 0;
        return modrm_len(idx + 1, fImm);
    }
    if (op == 0x0F) {
        if (idx + 1 >= code.size()) return 0;
        uint8_t op2 = code[idx + 1];
        len++;
        if (op2 >= 0x80 && op2 <= 0x8F) return (idx + 5 < code.size()) ? (len + 4) : 0;
        if (op2 == 0x31 || op2 == 0xA2 || op2 == 0x05 || op2 == 0x0B || (op2 >= 0xC8 && op2 <= 0xCF)) {
            return len;
        }
        if (op2 == 0xBA || (op2 >= 0x70 && op2 <= 0x73) || op2 == 0xC2 ||
            (op2 >= 0xC4 && op2 <= 0xC6) || op2 == 0xA4 || op2 == 0xAC) {
            return modrm_len(idx + 2, 1);
        }
        return modrm_len(idx + 2, 0);
    }
    return 0; // unknown
}

void* InstallInlineHook(void* target, void* detour) {
    if (!target || !detour) return nullptr;
    uint8_t* src = static_cast<uint8_t*>(target);
    std::span<const uint8_t> codeWindow{src, 32};

    size_t stolen = 0;
    while (stolen < 5) {
        size_t ilen = InsnLen32(codeWindow.subspan(stolen));
        if (ilen == 0) return nullptr;
        stolen += ilen;
    }

    uint8_t* tramp = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, stolen + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return nullptr;

    std::memcpy(tramp, src, stolen);

    // Relocate any rel32 CALL/JMP/Jcc inside the stolen prologue; reject short rel8 branches.
    size_t pos = 0;
    while (pos < stolen) {
        size_t ilen = InsnLen32(codeWindow.subspan(pos));
        if (ilen == 0) {
            VirtualFree(tramp, 0, MEM_RELEASE);
            return nullptr;
        }
        size_t opIdx = pos;
        while (opIdx < pos + ilen) {
            uint8_t b = src[opIdx];
            if (b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
                b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x64 || b == 0x65) {
                ++opIdx;
            } else {
                break;
            }
        }
        if (opIdx < pos + ilen) {
            uint8_t op = src[opIdx];
            if (op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3)) {
                VirtualFree(tramp, 0, MEM_RELEASE);
                return nullptr;
            }
            size_t dispOff = 0;
            if ((op == 0xE8 || op == 0xE9) && opIdx + 5 <= pos + ilen) {
                dispOff = opIdx + 1;
            } else if (op == 0x0F && opIdx + 1 < pos + ilen &&
                       src[opIdx + 1] >= 0x80 && src[opIdx + 1] <= 0x8F &&
                       opIdx + 6 <= pos + ilen) {
                dispOff = opIdx + 2;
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

    DWORD oldProt = 0;
    if (!VirtualProtect(src, stolen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return nullptr;
    }
    src[0] = 0xE9;
    int32_t hook_disp = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(detour) - reinterpret_cast<uintptr_t>(src + 5));
    std::memcpy(src + 1, &hook_disp, 4);
    for (size_t i = 5; i < stolen; ++i) src[i] = 0x90;
    VirtualProtect(src, stolen, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), src, stolen);
    return tramp;
}

void* FindFunctionByStringXref(HMODULE mod, std::string_view needle) {
    if (!mod || needle.empty()) return nullptr;
    auto base = reinterpret_cast<const uint8_t*>(mod);
    auto dos  = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto nt   = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    const uint32_t imgSize = nt->OptionalHeader.SizeOfImage;
    std::span<const IMAGE_SECTION_HEADER> secs{IMAGE_FIRST_SECTION(nt), nt->FileHeader.NumberOfSections};
    const uint8_t* strAddr = nullptr;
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

    for (const auto& sec : secs) {
        uint32_t sSize = safeSecSize(sec);
        if (sSize < needle.size()) continue;
        std::span<const uint8_t> secSpan{base + sec.VirtualAddress, sSize};
        auto it = std::search(secSpan.begin(), secSpan.end(),
                              reinterpret_cast<const uint8_t*>(needleBytes.data()),
                              reinterpret_cast<const uint8_t*>(needleBytes.data()) + needleBytes.size());
        if (it != secSpan.end()) {
            strAddr = &(*it);
            break;
        }
    }
    if (!strAddr) return nullptr;

    uint32_t targetVA = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(strAddr));
    for (const auto& sec : secs) {
        if (!(sec.Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint32_t cSize = safeSecSize(sec);
        if (cSize < 4) continue;
        std::span<const uint8_t> codeSec{base + sec.VirtualAddress, cSize};
        for (size_t off = 0; off + 4 <= codeSec.size(); ++off) {
            if (ReadUnaligned<uint32_t>(codeSec.subspan(off, 4)) == targetVA) {
                size_t backLimit = (off > 0x400) ? (off - 0x400) : 0;
                for (size_t k = off; ; --k) {
                    if (k + 2 < codeSec.size() &&
                        codeSec[k] == 0x55 && codeSec[k + 1] == 0x8B && codeSec[k + 2] == 0xEC) {
                        if (k == 0 || codeSec[k - 1] == 0xCC || codeSec[k - 1] == 0x90 || codeSec[k - 1] == 0xC3) {
                            return const_cast<uint8_t*>(codeSec.data() + k);
                        }
                    }
                    if (k <= backLimit) break;
                }
            }
        }
    }
    return nullptr;
}

} // namespace hook
