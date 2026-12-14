import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
from wave_lifter import WaveLifter
from mass_production_factory import compile_chunk_worker, GEN_DIR, MASS_OBJ_DIR

PE_PATH = _os.path.join(_SKYRECOM_WS, 'The Elder Scrolls V Skyrim - Legendary Edition', 'TESV.exe.unpacked.exe')

def main():
    print("=== COMPILANDO CHUNK RECOMP_6910 (SUB_00F56723 & SUB_00F66BF0) ===")
    vas = [0x00F56723, 0x00F66BF0]
    lifter = WaveLifter(PE_PATH)
    
    chunk_idx = 6910
    c_file = f"recomp_{chunk_idx:04d}.c"
    c_path = os.path.join(GEN_DIR, c_file)
    o_file = f"recomp_{chunk_idx:04d}.o"
    o_path = os.path.join(MASS_OBJ_DIR, o_file)
    
    chunks_written, next_idx, errors = lifter.lift_batch_to_chunks(
        vas, set(vas), GEN_DIR, start_chunk_idx=chunk_idx, split=10
    )
    print(f"Chunks escritos: {chunks_written}")
    if errors:
        print(f"Erros de lifting: {errors}")
        sys.exit(1)
        
    print(f"Compilando {c_path} -> {o_path}...")
    res = compile_chunk_worker((c_path, o_path))
    print("Resultado da compilação:", res)
    if res["status"] != "PASS":
        sys.exit(1)
        
    print(f"Chunk recomp_{chunk_idx:04d} compilado com sucesso!")

if __name__ == "__main__":
    main()
