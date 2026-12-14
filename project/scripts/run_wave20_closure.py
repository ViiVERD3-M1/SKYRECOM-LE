import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
import os
import sys
import json
import time
from mass_production_factory import MassProductionFactory, CLANG_PATH, READELF_PATH, INC_RECOMP32, INC_RECOMP32_CPU, INC_PILOT, INC_HEADERS, sha256_file, compile_chunk_worker
from concurrent.futures import ProcessPoolExecutor, as_completed

FEEDBACK_JSON = _os.path.join(_SKYRECOM_WS, 'project', 'discovery', 'realimentacao_destinos_pendentes.json')
MASS_OBJ_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')
GEN_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'generated', 'campaign')
CHECKPOINT_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'checkpoints')
MANIFEST_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'manifests')
QUARANTINE_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'quarantine')
REPORT_MD = _os.path.join(_SKYRECOM_WS, 'project', 'reports', 'M04-B-WAVE20-CLOSURE.md')

def main():
    t0 = time.time()
    print("=== M04-B: INICIANDO WAVE 20 — FECHAMENTO DOS 465 SÍMBOLOS RESIDUAIS ===")
    
    # 1. Load the 465 targets
    with open(FEEDBACK_JSON, "r", encoding="utf-8") as f:
        feedback_data = json.load(f)
        targets = feedback_data.get("targets", feedback_data)
        
    target_vas = [int(t["va"], 16) for t in targets]
    print(f"Total de alvos a recompilar: {len(target_vas)}")
    
    # 2. Check existing objects to get next chunk index
    existing_objs = [f for f in os.listdir(MASS_OBJ_DIR) if f.startswith("recomp_") and f.endswith(".o")]
    start_chunk_idx = len(existing_objs)
    print(f"Objetos existentes em mass: {start_chunk_idx}. Próximo índice de chunk: {start_chunk_idx}")
    
    # 3. Instantiate MassProductionFactory with 5 workers
    factory = MassProductionFactory(max_workers=5)
    
    # Run Wave 20
    wave_name = "Wave_20"
    print(f"\nExecutando {wave_name} com {len(target_vas)} alvos (chunk inicial: {start_chunk_idx})...")
    ok = factory.run_wave(wave_name, target_vas, start_chunk_idx=start_chunk_idx, split=10)
    
    if not ok:
        print(f"ERRO: {wave_name} apresentou falhas na compilação!")
        sys.exit(1)
        
    print(f"\n{wave_name} CONCLUÍDA COM SUCESSO EM {time.time()-t0:.2f}s!")

if __name__ == "__main__":
    main()
