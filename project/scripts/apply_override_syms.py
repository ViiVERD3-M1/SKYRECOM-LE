import os as _os
import sys as _sys
from pathlib import Path as _Path
_SKYRECOM_WS = str(_Path(__file__).resolve().parents[2])
_sys.path.insert(0, _os.path.join(_SKYRECOM_WS, "project", "scripts"))
from toolchain_paths import NDK_BIN as _NDK_BIN
import os, subprocess, sys

MASS_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'objects', 'mass')
OBJCOPY = _os.path.join(_NDK_BIN, 'llvm-objcopy.exe')
LLVM_NM = _os.path.join(_NDK_BIN, 'llvm-nm.exe')

# Symbols to weaken (pure leaf/NEON overrides in neon_overrides.o win over weak guest .o symbols)
WEAKEN = [
    "sub_00472580", "sub_00B1B6C0", "sub_00F52E30", "sub_00474CD0", "sub_00447ED0",
    "sub_00F60C6C", "sub_00CEC220", "sub_00AFC100", "sub_004EC9C0",
    # Onda 2 simpleperf-driven NEON / CRT / C overrides (9 new hotspots -> 21 total)
    "sub_00F52240",  # MSVC CRT memset
    "sub_00CAFD70",  # BSRenderPass sorted bucket insert (1.37% Main)
    "sub_004D4310",  # hkQuaternion::normalize (1.26% Worker1)
    "sub_0040A4B0",  # NiPoint3::Length (0.82% Main)
    "sub_00AD21B0",  # NiBound::Update(NiBound, NiTransform) (0.80% Worker1)
    "sub_00D566A0",  # hkPointerMap::getWithDefault (0.74% Worker1)
    "sub_00B07B90",  # BSCullingProcess::TestBaseVisibility (0.67% Main + 6x sub_00472580)
    "sub_004D52C0",  # TLS-cached object getter (0.61% Worker1)
    "sub_004488B0",  # NiMatrix3::Transpose (0.54% Main)
    # Onda 3 simpleperf-driven Main-thread culling & vector NEON overrides (4 new -> 25 total)
    "sub_00420560",  # NiPoint3::UnitCross (0.70% Main)
    "sub_00AFBF80",  # BSMultiBoundAABB::WithinFrustum 8-corner test (0.59% Main)
    "sub_00B1B650",  # NiFrustumPlanes::TestBoundAndPrune (called by BSPortalGraph)
    "sub_00B19EB0",  # BSPortalGraph occlusion BSP walk (1.06% self + 2.81% sub_00B1B6C0 inlined)
    # Onda 4B simpleperf Whiterun Creation Engine renderer & culling overrides (4 new -> 29 total)
    "sub_00CA0B50",  # BSLightingShader scaled RGB color writer (0.45% Main)
    "sub_00AAF430",  # NiAVObject::Cull fast early-out + tail-call PIC (0.82% Main)
    "sub_00AAE130",  # NiNode::OnVisible loop with inlined hidden-child skip (0.43% Main)
    "sub_00CEC590",  # BSShader render-pass dispatcher loop (0.60% Main)
    # Onda 5 simpleperf Markarth heavy-scene NEON & culling overrides (6 new -> 35 total)
    "sub_0064BBC0",  # hkQuaternion::setMul (2.62% Workers, NEON)
    "sub_00ABED70",  # NiPlane::NiPlane(p0, p1, p2) (2.03% Main, NEON)
    "sub_00D5C730",  # hkQsTransform::transformPoint (1.28% Workers, NEON)
    "sub_00ACE100",  # BSCullingProcess::Process 6-plane cull + PIC (1.22% Main)
    "sub_00AC4970",  # NiBound::Merge (1.07% Workers, Native)
    "sub_00D6CE70",  # hkaPose::convertModelSpaceToLocalSpace (0.96% Workers, NEON)
    # MALVYR 9 Master Plan Onda 4 universal ARMv8-A leaf overrides (5 new -> 40 total)
    "sub_00CA3FC0",  # BSTScatterTable shader/material bucket lookup (0.58% Main)
    "sub_00D5C690",  # hkVector4::setRotatedDir (Havok Workers, NEON)
    "sub_00D38E60",  # hkMatrix3::set(hkQuaternion) (Havok Workers, NEON)
    "sub_00E07280",  # hkaSplineCompressedAnimation cubic B-spline blend (0.61% Worker1, NEON)
    "sub_00A4A5D0",  # BSCRC32 8-byte unrolled hash (0.67% Worker1, Native C)
    # MALVYR 9 Master Plan Onda 5 Whiterun universal ARMv8-A leaf overrides (4 new -> 44 total)
    "sub_00B19BE0",  # BSPortalGraph visibility flag scatter restore (0.47% libTESV)
    "sub_00B19BA0",  # BSPortalGraph visibility flag gather save (0.30% libTESV)
    "sub_006AE350",  # Actor process level byte getter (0.37% libTESV)
    "sub_00B2C970",  # 3D cubic Horner Bezier evaluator (0.33% libTESV)
    # Fase A2 CPU Bottleneck Elimination overrides (4 new -> 48 total)
    "sub_0045C640",  # 64-bit bitflag test (eliminates __allshl ICALL, 1.44% Main)
    "sub_0040A760",  # BaseExtraList::HasType leaf bitmask test
    # ARM-2 3-Scene Profile overrides (Helgen + Whiterun + Markarth)
    "sub_00B07C80",  # BSCullingProcess::Process (eliminates 0x400 stack alloc + tail-call sub_00ACE100)
    "sub_00CB0090",  # BSBatchRenderer::RenderPassImmediately (2.44% Main Markarth)
    # Wave 10 Universal ARM64 CPU & Thermal Liberation (All-Map + NPC Crowds)
    "sub_00CE0110",  # NiDX9DataStream vertex buffer packer (NPC crowd killer #1)
    "sub_00AAD9A0",  # NiNode::UpdateDownwardPass (Cross-scene Worker hotspot + direct C recursion)
    # Wave 11 NPC Animation + Renderer Texture Bind + Handle Lookup Overrides
    "sub_00E08F50",  # hkaSplineCompressedAnimation::unpackQuaternion40 (1.89% Helgen Workers)
    "sub_00C95600",  # BSGraphics::Renderer::SetTexture (1.21% Helgen, 1.15% Markarth Main)
    "sub_004951F0",  # NiPointer<TESObjectREFR>::LookupByHandle (1.10% Helgen, 0.84% Whiterun Workers)
    # Wave 15 NPC Skeleton + Scene-Graph Pure-Leaf NEON Overrides
    "sub_00AB5370",  # NiAVObject::UpdateWorldData core (eliminates sub_004EC9C0 + rep movsd + 4x x87)
    "sub_00ABDEC0",  # BSFlattenedBoneTree::UpdateBoneArray (NPC skeleton bone loop, 0.78% + 0.85% sub_004EC9C0)
    # RaceMenu Large Hair/Asset Pack Precache Killer (matches PC chargen.dll bDisableHeadPartPrecache=1)
    "sub_008868C0",  # PrecacheCharGen / RaceSexMenu eager headpart precache
    # Wave 16 PGO-driven top hotspots (241.7M real gameplay executions)
    "sub_00401710",  # BSSpinLock::Lock (27.1M + ~100M spin IAT trampoline eliminator)
    "sub_00F52483",  # MSVC CRT _stricmp_ascii (87.4M)
    "sub_00A4A570",  # BSCRC32_u32 (64.5M)
    "sub_00F5D180",  # MSVC CRT strcmp (62.7M -> Bionic NEON)
    # Wave 17 Plan 2 -> 1 -> 4A -> 3 (Zero-Graphical-Loss Engine HLE)
    # Step 2: Native Android ARM64 libz.so BSA / ESS / SWF inflate
    "sub_0091A5E0",  # zlib inflateInit2_
    "sub_0091A6B0",  # zlib inflateInit_
    "sub_0091A580",  # zlib inflateReset
    "sub_0091A7C0",  # zlib inflate
    "sub_0091BDC0",  # zlib inflateEnd
    # Step 1: Native ARM64 NEON scene, skinning & culling loops (~160M PGO)
    "sub_00CC4AC0",  # Bone palette 3x4 (48B) matrix gather loop (25.8M)
    "sub_004A81B0",  # NiPointer/BSIntrusiveRefCounted assign (39.5M)
    "sub_00B72370",  # Linear container index search (48.8M)
    "sub_00B1F820",  # BSPortalGraph/BSMultiBound cull dispatch loop (24.8M)
    "sub_00AD2450",  # NiSkinInstance multi-bone world bound merge loop (21.6M)
    # Step 3: Native ARM64 MemoryManager / BSFixedString fast paths (~164M PGO)
    "sub_00A50A30",  # BSFixedString atomic refcount add (40.2M)
    "sub_00A50620",  # BSFixedString case-insensitive CRC16 hash (37.2M)
    "sub_00A4B0F0",  # BSLock InterlockedDecrement wrapper (31.3M)
    "sub_00A4AEE0",  # MemoryManager/SmallBlockAllocator shared lock (30.4M)
    "sub_00A50D50",  # BSFixedString copy constructor (25.0M)
    # Wave 18: Pure ARM64 / NEON CPU Acceleration (Main Thread + Havok Workers + Core)
    "sub_00CE3E00",  # NiDX9DataStream vertex attribute packer (0.75% Main, 0 icalls)
    "sub_00C1B1A0",  # Havok hkbBlenderGenerator / hkaPose NEON bone blend (0.68% W1, 398 XMM)
    "sub_00D77490",  # Havok hkQsTransform translation NEON scale (19.4M PGO)
    "sub_00486C20",  # NiMatrix3::TransposeTimes(out, vec, mat) NEON (27.6M PGO)
    "sub_004322E0",  # Linked-list 32-bit key -> 16-bit value lookup (25.5M PGO)
    "sub_00E1D3F0",  # Havok 64-bit pair quicksort (16.1M PGO)
    "sub_00C937A0",  # BSGeometry shader check + 2-slot lock-free PICs (0.96% Main + 21.0M)
    "sub_00CAFDF0",  # BSBatchRenderer render-pass execute + 2-slot PICs (0.70% Main)
    "sub_00B1FAE0",  # BSCullingProcess bound dispatch + PICs + inline bump (0.52% Main)
    "sub_00D82FE0",  # Havok hkaPose::accessBoneModelSpace NEON (38.7M PGO, 415 XMM)
    # Wave 19: 10.5-Min Live simpleperf Main + Workers Acceleration
    "sub_00C6EF20",  # Render-pass freelist pop + sub_00CB6470 (0.46% Main)
    "sub_00AAE1D0",  # NiNode::GetObjectByName + 2-slot PIC (0.65% Main)
    "sub_00C92D40",  # BSShaderAccumulator pass enqueue + 2 PICs (0.72% Main)
    "sub_00B1F9B0",  # BSCullingProcess::AppendToVisibleArray inline bump (0.73% Main)
    "sub_00C76A60",  # Recursive NiAVObject tree check + 3 PICs (0.65% Main)
    "sub_00B07F40",  # BSCullingProcess::Process wrapper + 2 PICs (0.43% Main)
    "sub_00AB53E0",  # Tail vtable[0x88] dispatch + 2-slot PIC (0.55% Workers)
    "sub_00406580",  # BSTScatterTable insert loop (0.46% Workers)
    "sub_004A9180",  # BSPointerHandle::GetPtr lookup + atomic dec + PIC (0.83% Workers)
    "sub_004C2C80",  # Visibility/bound check + PIC + native float (0.72% Workers)
    "sub_00AADD00",  # NiNode::UpdateWorldBound + 2 PICs + 16B copy (0.94% Workers)
    "sub_00AADB00",  # NiNode::UpdateSelectedDownwardPass + 3 PICs (1.09% Workers)
]

# Symbols to redefine to *_orig (so neon_overrides.o / skse_bridge.o provide sub_XXXX and call sub_XXXX_orig)
REDEFINE = [
    # NEON / math / hotspot / CTD-shield overrides
    "sub_00F531CC", "sub_00F52D70", "sub_00F52D84",
    "sub_0040A8A0",  # BaseExtraList::GetByType (TLS fast path, 9.71% of 6 threads)
    "sub_00B334F0",  # NavMesh NULL triangle array CTD shield
    "sub_00B4A490",  # NavMesh Z-height NULL triangles/vertices CTD shield (session5)
    "sub_00B4A7E0",  # NavMesh edge-intersect NULL triangles/vertices CTD shield
    "sub_00B4A8E0",  # NavMesh edge-classify NULL triangles/vertices CTD shield
    "sub_00CDA260",  # NiSkinInstance::CalculateBoneMatrices (NEON 3x4 + cold fallback to _orig)
    "sub_00A4DCF0",  # MemoryHeap::ctor SKSE Memory Patch (Default Heap Block 1: 256 MiB -> 512 MiB)
    # Wave 17 Step 3: Safe MemoryManager / ScrapHeap fast paths (cold fallback to _orig)
    "sub_00A49B80",  # BSTArray/ScrapHeap fast bump index (48.4M)
    "sub_00A4F0F0",  # MemoryHeap::InsertFreeBlock fast bucket <=512B (22.7M)
    "sub_00A49530",  # ScrapHeap::Allocate fast bump
    # Wave 18: Safe BSFixedString / CRT / BSTScatterTable fast paths (cold fallback to _orig)
    "sub_00A51C20",  # BSFixedString::Release atomic CAS fast path (44.3M PGO)
    "sub_00A511B0",  # BSFixedString::~BSFixedString inline CAS fast path (29.7M PGO)
    "sub_00A51280",  # BSFixedString::operator= inline CAS fast path (17.8M PGO)
    "sub_00F52317",  # MSVC CRT memcpy_s -> Bionic NEON memcpy (26.0M PGO)
    "sub_00F52591",  # MSVC CRT _stricmp inline ASCII fast path (16.1M PGO)
    "sub_00CB1E80",  # BSTScatterTable::InsertOrFind fast path (23.8M PGO)
    # Wave 19: AI ProcessLists O(N^2) -> O(1) hash-set dedup (cold one-time init fallback to _orig)
    "sub_0074FFC0",  # AI ProcessLists update (1.68% Workers)
    # SKSE-01-CORE native function-boundary hooks (zero x86 byte patching)
    "sub_008F9720",  # RegisterPapyrusFunctions
    "sub_008D4C40",  # SkyrimVM::UnregisterFromSleep_Internal (FormDelete)
    "sub_008D5DF0",  # SkyrimVM::RevertGlobalData_Internal
    "sub_008CD8F0",  # SkyrimVM::SaveRegSleepEventHandles_Internal
    "sub_008D3DB0",  # SkyrimVM::LoadRegSleepEventHandles_Internal
    "sub_00A60200",  # GFxMovieDef::CreateInstance -> GFxMovieView* (InstallHooks)
    "sub_00A60FE0",  # GFxLoader::ctor (Translation::ImportTranslationFiles)
    "sub_00A5C270",  # UIManager::ProcessEventQueue
    "sub_006A0B30",  # BSTaskPool::ProcessTaskQueue
    "sub_00774F20",  # PlayerControls::ctor (Event sinks)
    "sub_00679200",  # BGSSaveLoadManager::SaveGame_HookTarget
    "sub_0067B720",  # BGSSaveLoadManager::LoadGame_HookTarget
    "sub_00682400",  # BGSSaveLoadManager::ProcessEvents_Internal
    "sub_00680350",  # DeleteSavegame_Hooked
    "sub_00575A20",  # TESQuest::NewGame_Internal
    "sub_00842140",  # StandardItemData::ctor_data (SkyUI extended data)
    "sub_00873D70",  # MagicItemData::ctor_data (SkyUI extended magic data)
    "sub_008A7020",  # Journal_SystemTab RequestVersionText (Pause menu SKSE version)
    "sub_0085C030",  # FavoritesMenu add favorite spell (SkyUI Quick/Favorites icons)
    "sub_0085C2E0",  # FavoritesMenu add favorite shout (SkyUI Quick/Favorites icons)
    "sub_0085C580",  # FavoritesMenu add favorite inventory items (SkyUI Quick/Favorites icons)
    "sub_0084B4C0",  # ContainerMenu category list builder (SkyUI ForceContainerCategorization)
    "sub_0084CD40",  # ConstructibleObjectMenu::SetData (Forge, Smelter, Tanning, Cooking icons)
    "sub_00856650",  # SmithingMenu::SetData (Grindstone, Armor Workbench icons)
    "sub_0084D560",  # AlchemyMenu::SetData (Alchemy Lab ingredient icons)
    "sub_0084E450",  # EnchantConstructMenu::SetData (Arcane Enchanter icons & disenchant)
    "sub_0084F7A0",  # AlchemyMenu::UpdateCategories (ExtendAlchemyCategories)
    "sub_00922ED0",  # GFxValue::ObjectInterface::Invoke (Alchemy SetCategoriesList)
    "sub_00739FD0",  # Crosshair_LookupREFRByHandle (Game.GetCurrentCrosshairRef)
    "sub_00699100",  # DataHandler::LoadScripts (SKSE kMessage_DataLoaded)
    "sub_006533D0",  # TESCamera::SetState (SKSE OnPlayerCameraState)
    "sub_00780920",  # Actor WeaponSwing (SKSE OnActorAction)
    "sub_0077FBB0",  # IHandlerFunctorTable::Dispatch (SKSE OnActorAction)
    "sub_00653C50",  # DialogueVoice_OpenFile (Clean-room Fuz Ro D-oh)
    "sub_00892CE0",  # SubtitleManager::ShowSubtitle (Clean-room Fuz Ro D-oh)
    "sub_00892AB0",  # SubtitleManager::Update (Clean-room Fuz Ro D-oh)
    "sub_00CAECB0",  # Main::DrawWorldAndUI entry (Pre-render HDT Physics / NiOverride bone step)
    # Core runtime Scaleform & Camera Adaptive Ultrawide Fix (works with & without SKSE)
    "sub_00A60C80",  # BSScaleformManager::LoadMovie
    "sub_00B17960",  # WorldSceneGraph::SetFOV (Hor+ FOV adaptation for World & RaceMenu)
    "sub_00895B90",  # UI3DSceneManager::SetFOV (Hor+ FOV adaptation for MainMenu/Loading/Inventory 3D)
    "sub_009261B0",  # GFxMovieView::Invoke (PlayStation / Xbox native SetPlatform button icons)
    "sub_00771D50",  # PlayerControls::ProcessLook (Simultaneous Mouse-Look camera with active Gamepad & zero cursor)
]

# Locate exact .o files containing any of these symbols (search quickly via generated filenames or scan)
# Map known .o files first, fallback to scan if needed
KNOWN_FILES = {
    "sub_00472580": None, "sub_00B1B6C0": None, "sub_00F52E30": "recomp_0769.o",
    "sub_00474CD0": None, "sub_00447ED0": None,
    "sub_00F60C6C": "recomp_0787.o", "sub_00CEC220": "recomp_0694.o",
    "sub_00AFC100": "recomp_3932.o", "sub_004EC9C0": "recomp_0195.o",
    "sub_00AB5370": "recomp_0571.o", "sub_00ABDEC0": "recomp_3812.o",
    "sub_008868C0": "recomp_2765.o", "sub_00A4DCF0": "recomp_3552.o",
    "sub_00F531CC": "recomp_0769.o", "sub_00F52D70": "recomp_0769.o", "sub_00F52D84": "recomp_0769.o",
    "sub_008F9720": "recomp_2960.o",
    "sub_008D4C40": "recomp_2891.o",
    "sub_008D5DF0": "recomp_2894.o",
    "sub_008CD8F0": "recomp_2884.o",
    "sub_008D3DB0": "recomp_2891.o",
    "sub_00A60200": "recomp_3597.o",
    "sub_00A60FE0": "recomp_3599.o",
    "sub_00A5C270": "recomp_3589.o",
    "sub_006A0B30": "recomp_1982.o",
    "sub_00774F20": "recomp_2231.o",
    "sub_00679200": "recomp_1922.o",
    "sub_0067B720": "recomp_1923.o",
    "sub_00682400": "recomp_1932.o",
    "sub_00680350": "recomp_1929.o",
    "sub_00575A20": "recomp_1478.o",
    "sub_00842140": "recomp_2675.o",
    "sub_00873D70": "recomp_2748.o",
    "sub_008A7020": "recomp_m07_0006.o",
    "sub_0085C030": "recomp_2712.o",
    "sub_0085C2E0": "recomp_2712.o",
    "sub_0085C580": "recomp_2712.o",
    "sub_0084B4C0": "recomp_2688.o",
    "sub_0084CD40": "recomp_2690.o",
    "sub_00856650": "recomp_2704.o",
    "sub_0084D560": "recomp_2691.o",
    "sub_0084E450": "recomp_2693.o",
    "sub_0084F7A0": "recomp_2696.o",
    "sub_00922ED0": "recomp_3034.o",
    "sub_00739FD0": "recomp_2140.o",
    "sub_00699100": "recomp_1973.o",
    "sub_006533D0": "recomp_0320.o",
    "sub_00780920": "recomp_2248.o",
    "sub_0077FBB0": "recomp_2245.o",
    "sub_00653C50": "recomp_1844.o",
    "sub_00892CE0": "recomp_0537.o",
    "sub_00892AB0": "recomp_2779.o",
    "sub_00CAECB0": "recomp_4640.o",
    "sub_00A60C80": "recomp_3598.o",
    "sub_00B17960": "recomp_0602.o",
    "sub_00895B90": "recomp_2784.o",
    "sub_009261B0": "recomp_3042.o",
    "sub_00771D50": "recomp_2226.o",
    # Onda 2 NEON / CRT / C overrides
    "sub_00F52240": "recomp_0767.o",
    "sub_00CAFD70": "recomp_4643.o",
    "sub_004D4310": "recomp_0169.o",
    "sub_0040A4B0": "recomp_0012.o",
    "sub_00AD21B0": "recomp_3841.o",
    "sub_00D566A0": "recomp_0723.o",
    "sub_00B07B90": "recomp_3957.o",
    "sub_00B07C80": "recomp_3958.o",
    "sub_00CB0090": "recomp_4643.o",
    "sub_004D52C0": "recomp_0173.o",
    "sub_004488B0": "recomp_0082.o",
    # Onda 3 NEON overrides
    "sub_00420560": "recomp_0048.o",
    "sub_00AFBF80": "recomp_3932.o",
    "sub_00B1B650": "recomp_3985.o",
    "sub_00B19EB0": "recomp_3985.o",
    # Onda 4B Creation Engine renderer & culling overrides
    "sub_00CA0B50": "recomp_4620.o",
    "sub_00AAF430": "recomp_3778.o",
    "sub_00AAE130": "recomp_3774.o",
    "sub_00CEC590": "recomp_0694.o",
    # Onda 5 Markarth heavy-scene NEON overrides (auto-located from generated/)
    "sub_0064BBC0": None,
    "sub_00ABED70": None,
    "sub_00D5C730": None,
    "sub_00ACE100": None,
    "sub_00AC4970": None,
    "sub_00D6CE70": None,
    # MALVYR 9 Master Plan Onda 4 universal ARMv8-A leaf overrides
    "sub_00CA3FC0": "recomp_4623.o",
    "sub_00D5C690": "recomp_4930.o",
    "sub_00D38E60": "recomp_0714.o",
    "sub_00E07280": "recomp_5238.o",
    "sub_00A4A5D0": "recomp_0552.o",
    # MALVYR 9 Master Plan Onda 5 Whiterun leaf overrides
    "sub_00B19BE0": "recomp_3985.o",
    "sub_00B19BA0": "recomp_3985.o",
    "sub_006AE350": "recomp_0376.o",
    "sub_00B2C970": "recomp_4032.o",
    # Fase A2 CPU Bottleneck Elimination + NavMesh CTD shield
    "sub_0045C640": "recomp_0098.o",
    "sub_0040A760": "recomp_0013.o",
    "sub_0040A8A0": "recomp_0013.o",
    "sub_00B334F0": "recomp_4037.o",
    "sub_00B4A490": "recomp_0614.o",
    "sub_00B4A7E0": "recomp_0614.o",
    "sub_00B4A8E0": "recomp_0614.o",
    # Wave 10 Universal ARM64 CPU & Thermal Liberation (All-Map + NPC Crowds)
    "sub_00CE0110": "recomp_are_incremental.o",
    "sub_00AAD9A0": "recomp_3773.o",
    "sub_00CDA260": "recomp_4695.o",
    # Wave 11 NPC Animation + Renderer Texture Bind + Handle Lookup Overrides
    "sub_00E08F50": "recomp_5241.o",
    "sub_00C95600": "recomp_4589.o",
    "sub_004951F0": "recomp_0139.o",
    # Wave 16 PGO-driven leaf overrides
    "sub_00401710": "recomp_0001.o",
    "sub_00A4A570": "recomp_0552.o",
    "sub_00F52483": "recomp_0767.o",
    "sub_00F5D180": "recomp_0783.o",
    # Wave 17 Plan 2 -> 1 -> 4A -> 3 (Zero-Graphical-Loss Engine HLE)
    "sub_0091A5E0": "recomp_0540.o",
    "sub_0091A6B0": "recomp_0540.o",
    "sub_0091A580": "recomp_0540.o",
    "sub_0091A7C0": "recomp_0540.o",
    "sub_0091BDC0": "recomp_0540.o",
    "sub_00CC4AC0": "recomp_4675.o",
    "sub_004A81B0": "recomp_0145.o",
    "sub_00B72370": "recomp_4130.o",
    "sub_00B1F820": "recomp_3991.o",
    "sub_00AD2450": "recomp_3842.o",
    "sub_00A50A30": "recomp_0558.o",
    "sub_00A50620": "recomp_0557.o",
    "sub_00A4B0F0": "recomp_0553.o",
    "sub_00A4AEE0": "recomp_0553.o",
    "sub_00A50D50": "recomp_0558.o",
    "sub_00A49B80": "recomp_0551.o",
    "sub_00A4F0F0": "recomp_3557.o",
    "sub_00A49530": "recomp_0549.o",
    # Wave 18: Pure ARM64 / NEON CPU Acceleration
    "sub_00CE3E00": "recomp_are_incremental.o",
    "sub_00C1B1A0": "recomp_4432.o",
    "sub_00D77490": "recomp_0735.o",
    "sub_00486C20": "recomp_0134.o",
    "sub_004322E0": "recomp_0897.o",
    "sub_00E1D3F0": "recomp_5281.o",
    "sub_00C937A0": "recomp_4587.o",
    "sub_00CAFDF0": "recomp_4643.o",
    "sub_00B1FAE0": "recomp_3991.o",
    "sub_00D82FE0": "recomp_5012.o",
    "sub_00A51C20": "recomp_0559.o",
    "sub_00A511B0": "recomp_0559.o",
    "sub_00A51280": "recomp_0559.o",
    "sub_00F52317": "recomp_0767.o",
    "sub_00F52591": "recomp_0767.o",
    "sub_00CB1E80": "recomp_4646.o",
    # Wave 19: 10.5-Min Live simpleperf Main + Workers Acceleration
    "sub_00C6EF20": "recomp_4546.o",
    "sub_00AAE1D0": "recomp_3774.o",
    "sub_00C92D40": "recomp_are_incremental.o",
    "sub_00B1F9B0": "recomp_3991.o",
    "sub_00C76A60": "recomp_0675.o",
    "sub_00B07F40": "recomp_3958.o",
    "sub_00AB53E0": "recomp_0571.o",
    "sub_00406580": "recomp_0821.o",
    "sub_004A9180": "recomp_0145.o",
    "sub_004C2C80": "recomp_1130.o",
    "sub_00AADD00": "recomp_3773.o",
    "sub_00AADB00": "recomp_3773.o",
    "sub_0074FFC0": "recomp_2160.o",
}

GEN_DIR = _os.path.join(_SKYRECOM_WS, 'project', 'recomp', 'generated')
missing = [s for s, fn in KNOWN_FILES.items() if fn is None]
if missing:
    for root, _, files in os.walk(GEN_DIR):
        for fn in files:
            if not fn.endswith(".c"): continue
            cand_o = fn.replace(".c", ".o")
            if not os.path.isfile(os.path.join(MASS_DIR, cand_o)):
                continue
            p = os.path.join(root, fn)
            with open(p, "r", encoding="utf-8", errors="ignore") as f:
                txt = f.read()
            for s in list(missing):
                if f"void {s}(void) {{" in txt:
                    KNOWN_FILES[s] = cand_o
                    missing.remove(s)
        if not missing: break

assert not missing, f"Could not locate .o for: {missing}"

# Group edits per .o file
READELF = OBJCOPY.replace("llvm-objcopy.exe", "llvm-readelf.exe")

def _func_location(obj_path, name):
    """Return (section_name, value) of defined FUNC symbol `name` in a relocatable ELF."""
    secs = {}
    out = subprocess.run([READELF, "-SW", obj_path], capture_output=True, text=True, check=True).stdout
    import re as _re
    for m in _re.finditer(r"\[\s*(\d+)\]\s+(\S+)\s+\S+\s+[0-9a-fA-F]+", out):
        secs[int(m.group(1))] = m.group(2)
    out = subprocess.run([READELF, "-sW", obj_path], capture_output=True, text=True, check=True).stdout
    for line in out.splitlines():
        p = line.split()
        if len(p) >= 8 and p[7] == name and p[3] == "FUNC":
            return secs[int(p[6])], int(p[1], 16)
    return None


def _alias_hook_target(obj_path, sym):
    """Hook model that ALSO intercepts same-object callers:
    keep `sym` as the (now weak) definition so every call site -- inside or outside this .o --
    links to the strong wrapper in skse_bridge.o, and expose the untouched body as `sym_orig`.
    (Plain --redefine-sym renamed intra-object call relocations to *_orig and silently bypassed
    the wrapper for callers living in the same recomp_NNNN.o.)"""
    orig = f"{sym}_orig"
    loc = _func_location(obj_path, sym)
    if loc is None:
        raise RuntimeError(f"{obj_path}: cannot locate FUNC {sym}")
    sec, val = loc
    subprocess.run([OBJCOPY, f"--weaken-symbol={sym}",
                    f"--add-symbol={orig}={sec}:0x{val:x},function,global", obj_path], check=True)


per_obj = {}
for s in WEAKEN:
    per_obj.setdefault(KNOWN_FILES[s], []).append(("weaken", s))
for s in REDEFINE:
    per_obj.setdefault(KNOWN_FILES[s], []).append(("redefine", s))

for obj_fn, ops in sorted(per_obj.items()):
    obj_path = os.path.join(MASS_DIR, obj_fn)
    assert os.path.isfile(obj_path), f"Missing {obj_path}"
    nm = subprocess.run([LLVM_NM, obj_path], capture_output=True, text=True, check=True).stdout
    defined_syms = {}
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            defined_syms[parts[2]] = parts[1]
    flags = []
    for kind, sym in ops:
        if kind == "weaken":
            if defined_syms.get(sym) == "T":
                flags.append(f"--weaken-symbol={sym}")
            elif defined_syms.get(sym) == "W":
                print(f"  [SKIP] {obj_fn}: {sym} already weak (W)")
            else:
                raise RuntimeError(f"{obj_fn}: expected T/W for {sym}, got {defined_syms.get(sym)}")
        elif kind == "redefine":
            orig = f"{sym}_orig"
            if defined_syms.get(orig) in ("T", "W") and defined_syms.get(sym) == "W":
                print(f"  [SKIP] {obj_fn}: {sym} already alias-hooked")
            elif defined_syms.get(orig) in ("T", "W"):
                # legacy rename-style object: restore original name, then alias-hook
                subprocess.run([OBJCOPY, f"--redefine-sym={orig}={sym}", obj_path], check=True)
                _alias_hook_target(obj_path, sym)
                print(f"  [CONVERT] {obj_fn}: {sym} legacy-redefine -> alias-hook")
            elif defined_syms.get(sym) in ("T", "W"):
                _alias_hook_target(obj_path, sym)
                print(f"  [ALIAS] {obj_fn}: {sym} alias-hooked")
            else:
                raise RuntimeError(f"{obj_fn}: expected {sym} or {orig}, got {defined_syms.get(sym)} / {defined_syms.get(orig)}")
    if flags:
        cmd = [OBJCOPY] + flags + [obj_path]
        print(f"  [PATCH] {obj_fn}: {' '.join(flags)}")
        subprocess.run(cmd, check=True)

print(f"All {len(WEAKEN) + len(REDEFINE)} override target symbols patched cleanly!")
