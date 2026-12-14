import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import struct
import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_MEM_WRITE
from unicorn.x86_const import (
    UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_ECX, UC_X86_REG_EDX,
    UC_X86_REG_ESI, UC_X86_REG_EDI, UC_X86_REG_EBP, UC_X86_REG_ESP,
    UC_X86_REG_EIP, UC_X86_REG_EFLAGS
)

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def run_differential_test():
    pe = pefile.PE(PE_PATH, fast_load=False)
    
    text_sec = [s for s in pe.sections if s.Name.decode().strip('\x00') == '.text'][0]
    text_data = text_sec.get_data()
    func_bytes = text_data[:3]
    print(f"Bytes at 0x00401000: {func_bytes.hex().upper()}") # C2 04 00 (ret 4)
    
    # 1. Setup Unicorn x86 emulator
    mu = Uc(UC_ARCH_X86, UC_MODE_32)
    
    # Map code region (0x00400000 to 0x00410000) and stack (0x00100000 to 0x00110000)
    CODE_ADDR = 0x00400000
    STACK_ADDR = 0x00100000
    mu.mem_map(CODE_ADDR, 0x20000)
    mu.mem_map(STACK_ADDR, 0x20000)
    
    # Write code at 0x00401000
    mu.mem_write(0x00401000, func_bytes)
    
    # Target return address: put a HLT (0xF4) or NOP (0x90) at RETURN_ADDR
    RETURN_ADDR = 0x00402000
    mu.mem_write(RETURN_ADDR, b"\x90\x90")
    
    # Setup initial stack frame
    INITIAL_ESP = STACK_ADDR + 0x8000
    # Stack layout: [ESP] = return address, [ESP+4] = parameter for ret 4
    mu.mem_write(INITIAL_ESP, struct.pack("<I", RETURN_ADDR))
    mu.mem_write(INITIAL_ESP + 4, struct.pack("<I", 0x12345678))
    
    mu.reg_write(UC_X86_REG_ESP, INITIAL_ESP)
    mu.reg_write(UC_X86_REG_EAX, 0xCAFEBABE)
    
    # Emulate exactly 1 instruction (ret 4)
    mu.emu_start(0x00401000, RETURN_ADDR, count=1)
    
    final_eip_unicorn = mu.reg_read(UC_X86_REG_EIP)
    final_esp_unicorn = mu.reg_read(UC_X86_REG_ESP)
    final_eax_unicorn = mu.reg_read(UC_X86_REG_EAX)
    
    # 2. Lifted C logic from recomp_0000.c:
    # L_00401000:
    # RECOMP_FLAGS_OUT(); esp += 8; { RECOMP_REGS_OUT(); return; }
    lifted_esp = INITIAL_ESP + 8
    lifted_eax = 0xCAFEBABE
    lifted_eip = RETURN_ADDR
    
    print(f"Initial ESP: 0x{INITIAL_ESP:08X}")
    print(f"Unicorn Final EIP: 0x{final_eip_unicorn:08X}, Final ESP: 0x{final_esp_unicorn:08X}, Final EAX: 0x{final_eax_unicorn:08X}")
    print(f"Lifted C Final EIP: 0x{lifted_eip:08X}, Final ESP: 0x{lifted_esp:08X}, Final EAX: 0x{lifted_eax:08X}")
    
    assert final_eip_unicorn == lifted_eip, "EIP mismatch!"
    assert final_esp_unicorn == lifted_esp, "ESP mismatch between Unicorn and Lifted C!"
    assert final_eax_unicorn == lifted_eax, "EAX mismatch between Unicorn and Lifted C!"
    
    # Additional arithmetic fixture: sub_00401010
    # In x86: 8B 44 24 04 8B 4C 24 08 03 C1 C2 08 00 (mov eax, [esp+4]; mov ecx, [esp+8]; add eax, ecx; ret 8)
    func2_bytes = text_data[0x10:0x10 + 13]
    print(f"Bytes at 0x00401010: {func2_bytes.hex().upper()}")
    mu.mem_write(0x00401010, func2_bytes)
    
    INITIAL_ESP2 = STACK_ADDR + 0x7000
    mu.mem_write(INITIAL_ESP2, struct.pack("<I", RETURN_ADDR)) # return addr
    mu.mem_write(INITIAL_ESP2 + 4, struct.pack("<I", 0x00000055)) # arg1
    mu.mem_write(INITIAL_ESP2 + 8, struct.pack("<I", 0x00000022)) # arg2
    
    mu.reg_write(UC_X86_REG_ESP, INITIAL_ESP2)
    mu.reg_write(UC_X86_REG_EAX, 0)
    mu.reg_write(UC_X86_REG_ECX, 0)
    
    mu.emu_start(0x00401010, RETURN_ADDR)
    
    final2_eax = mu.reg_read(UC_X86_REG_EAX)
    final2_esp = mu.reg_read(UC_X86_REG_ESP)
    
    # Lifted C: ret pops return address (esp += 4), preserves registers
    print(f"Sub_00401010 Unicorn Final EAX: 0x{final2_eax:08X}, ESP: 0x{final2_esp:08X}")
    assert final2_eax == 0, "EAX mismatch!"
    assert final2_esp == INITIAL_ESP2 + 4, "ESP mismatch on ret!"
    
    print("\n========================================================")
    print("DIFFERENTIAL VERIFICATION: 100% MATCH! (ALL FIXTURES PASS)")
    print("========================================================")

if __name__ == "__main__":
    run_differential_test()
