import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_32

sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp', 'tools', 'pe'))
sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp', 'tools', 'disasm'))
sys.path.insert(0, _os.path.join(_SKYRECOM_WS, 'tools', 'pcrecomp', 'tools', 'lift'))

from pe_analyze import analyze_pe, build_iat_map
from lift32 import Lifter
from generate import true_extent, linear_disassemble_function, lift_function_linear, write_chunk, EXTENT_REACH

class WaveLifter:
    def __init__(self, pe_path):
        self.pe_path = pe_path
        self.info = analyze_pe(pe_path)
        self.iat = build_iat_map(self.info)
        self.cs = self.info.code_start
        self.ce = self.info.code_end
        self.base = self.info.image_base
        
        self.pe = pefile.PE(pe_path)
        self.mapped = self.pe.get_memory_mapped_image()
        self.code = self.mapped[self.cs - self.base:self.ce - self.base].ljust(self.ce - self.cs, b'\0')
        self.read = lambda va, n: self.mapped[va - self.base:va - self.base + n] if 0 <= va - self.base < len(self.mapped) else None
        
        self.md = Cs(CS_ARCH_X86, CS_MODE_32)
        self.md.detail = True
        
        # Initialize Lifter
        self.lifter = Lifter(iat_map=self.iat, precise_carry=True, precise_sbb=True)

    def lift_single_function(self, addr, catalog_entries):
        name = f"sub_{addr:08X}"
        try:
            reached, behind, called = set(), set(), set()
            end, clean = true_extent(
                self.md, self.code, self.cs, addr, min(addr + EXTENT_REACH, self.ce),
                catalog_entries, reached=reached, behind=behind, called=called, read=self.read
            )
            lo = min(reached) if reached else addr
            insns, leaders = (linear_disassemble_function(self.md, self.code, self.cs, lo, end, reached=reached)
                              if end > addr else ([], None))
            if leaders is not None:
                leaders.add(addr)
            
            if insns:
                body = lift_function_linear(self.lifter, name, insns, leaders, addr)
            else:
                raise RuntimeError(f"WaveLifter: No instructions decoded for {name} at 0x{addr:08X} - empty functions prohibited")
            return body, addr, name, None
        except Exception as e:
            raise RuntimeError(f"WaveLifter failed for {name} at 0x{addr:08X}: {e}")

    def lift_batch_to_chunks(self, root_vas, catalog_entries, out_dir, start_chunk_idx=802, split=10):
        os.makedirs(out_dir, exist_ok=True)
        chunks_written = []
        errors = {}
        
        funcs_in_chunk = []
        curr_chunk_idx = start_chunk_idx
        
        for va in root_vas:
            body, addr, name, err = self.lift_single_function(va, catalog_entries)
            if err:
                errors[name] = err
            funcs_in_chunk.append((body, addr, name))
            
            if len(funcs_in_chunk) >= split:
                write_chunk(out_dir, curr_chunk_idx, funcs_in_chunk)
                chunks_written.append(f"recomp_{curr_chunk_idx:04d}.c")
                curr_chunk_idx += 1
                funcs_in_chunk = []
                
        if funcs_in_chunk:
            write_chunk(out_dir, curr_chunk_idx, funcs_in_chunk)
            chunks_written.append(f"recomp_{curr_chunk_idx:04d}.c")
            curr_chunk_idx += 1
            
        return chunks_written, curr_chunk_idx, errors

if __name__ == "__main__":
    lifter = WaveLifter(_os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe'))
    sample_vas = [0x004011C0, 0x00401210, 0x00401250]
    chunks, next_idx, errs = lifter.lift_batch_to_chunks(sample_vas, set(sample_vas), _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'generated', 'test_sample'), start_chunk_idx=9999, split=2)
    print("Chunks written:", chunks)
    print("Next chunk index:", next_idx)
    print("Errors:", errs)
