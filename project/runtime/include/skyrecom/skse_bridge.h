#ifndef SKYRECOM_SKSE_BRIDGE_H
#define SKYRECOM_SKSE_BRIDGE_H

/*
 * SKYRECOM LE — Native SKSE 1.7.3 Hook Bridge (libTESV.so <-> libskyrecom_skse.so)
 *
 * Replaces x86 inline byte patching (WriteRelCall / WriteRelJump) with zero-patch
 * function-boundary wrappers via --redefine-sym=sub_XXXXXXXX=sub_XXXXXXXX_orig.
 *
 * When libskyrecom_skse.so is NOT loaded, every hook slot is NULL and the wrapper
 * tail-calls sub_XXXXXXXX_orig directly with near-zero overhead.
 * When libskyrecom_skse.so IS loaded, it registers its native ARM64 C++ callbacks
 * via skyrecom_skse_bridge_register() and invokes the originals through the
 * exported *_orig function pointers in skyrecom_skse_originals_t.
 */

#include "skyrecom/types.h"
#include "skyrecom/dispatcher.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SKYRECOM_SKSE_HOOK_REGISTER_PAPYRUS     = 0,  /* 0x008F9720 RegisterPapyrusFunctions(__cdecl) */
    SKYRECOM_SKSE_HOOK_VM_FORM_DELETE       = 1,  /* 0x008D4C40 SkyrimVM::UnregisterFromSleep_Internal */
    SKYRECOM_SKSE_HOOK_VM_REVERT_GLOBAL     = 2,  /* 0x008D5DF0 SkyrimVM::RevertGlobalData_Internal */
    SKYRECOM_SKSE_HOOK_VM_SAVE_GLOBAL       = 3,  /* 0x008CD8F0 SkyrimVM::SaveRegSleepEventHandles_Internal */
    SKYRECOM_SKSE_HOOK_VM_LOAD_GLOBAL       = 4,  /* 0x008D3DB0 SkyrimVM::LoadRegSleepEventHandles_Internal */
    SKYRECOM_SKSE_HOOK_GFX_CREATE_MOVIE     = 5,  /* 0x00A60200 GFxMovieDef::CreateInstance -> GFxMovieView* */
    SKYRECOM_SKSE_HOOK_GFX_LOADER_CTOR      = 6,  /* 0x00A60FE0 GFxLoader::ctor (Translation import) */
    SKYRECOM_SKSE_HOOK_UI_PROCESS_QUEUE     = 7,  /* 0x00A5C270 UIManager::ProcessEventQueue */
    SKYRECOM_SKSE_HOOK_TASK_PROCESS_QUEUE   = 8,  /* 0x006A0B30 BSTaskPool::ProcessTaskQueue */
    SKYRECOM_SKSE_HOOK_PLAYER_CONTROLS_CTOR = 9,  /* 0x00774F20 PlayerControls::ctor (Event sinks) */
    SKYRECOM_SKSE_HOOK_SAVE_GAME            = 10, /* 0x00679200 BGSSaveLoadManager::SaveGame_HookTarget */
    SKYRECOM_SKSE_HOOK_LOAD_GAME            = 11, /* 0x0067B720 BGSSaveLoadManager::LoadGame_HookTarget */
    SKYRECOM_SKSE_HOOK_SAVELOAD_PROCESS     = 12, /* 0x00682400 BGSSaveLoadManager::ProcessEvents_Internal */
    SKYRECOM_SKSE_HOOK_DELETE_SAVE          = 13, /* 0x00680350 DeleteSavegame_Hooked */
    SKYRECOM_SKSE_HOOK_NEW_GAME             = 14, /* 0x00575A20 TESQuest::NewGame_Internal */
    SKYRECOM_SKSE_HOOK_STD_ITEM_DATA_CTOR   = 15, /* 0x00842140 StandardItemData::ctor_data */
    SKYRECOM_SKSE_HOOK_MAGIC_ITEM_DATA_CTOR = 16, /* 0x00873D70 MagicItemData::ctor_data */
    SKYRECOM_SKSE_HOOK_SYSTEM_VERSION       = 17, /* 0x008A7020 Journal_SystemTab version text */
    SKYRECOM_SKSE_HOOK_FAV_ADD_SPELL        = 18, /* 0x0085C030 FavoritesMenu add favorite spell */
    SKYRECOM_SKSE_HOOK_FAV_ADD_SHOUT        = 19, /* 0x0085C2E0 FavoritesMenu add favorite shout */
    SKYRECOM_SKSE_HOOK_FAV_ADD_ITEMS        = 20, /* 0x0085C580 FavoritesMenu add favorite inventory items */
    SKYRECOM_SKSE_HOOK_CONTAINER_CATEGORIES = 21, /* 0x0084B4C0 ContainerMenu category list builder (SkyUI ForceContainerCategorization) */
    SKYRECOM_SKSE_HOOK_CRAFT_CONSTRUCTIBLE  = 22, /* 0x0084CD40 ConstructibleObjectMenu::SetData (Forge, Smelter, Tanning, Cooking) */
    SKYRECOM_SKSE_HOOK_CRAFT_SMITHING       = 23, /* 0x00856650 SmithingMenu::SetData (Grindstone, Armor Workbench) */
    SKYRECOM_SKSE_HOOK_CRAFT_ALCHEMY        = 24, /* 0x0084D560 AlchemyMenu::SetData (Alchemy Lab Ingredients) */
    SKYRECOM_SKSE_HOOK_CRAFT_ENCHANT        = 25, /* 0x0084E450 EnchantConstructMenu::SetData (Arcane Enchanter) */
    SKYRECOM_SKSE_HOOK_ALCHEMY_CATS         = 26, /* 0x0084F7A0 AlchemyMenu::UpdateCategories (ExtendAlchemyCategories) */
    SKYRECOM_SKSE_HOOK_GFX_OBJ_INVOKE       = 27, /* 0x00922ED0 GFxValue::ObjectInterface::Invoke (Alchemy SetCategoriesList) */
    SKYRECOM_SKSE_HOOK_CROSSHAIR_LOOKUP     = 28, /* 0x00739FD0 Crosshair_LookupREFRByHandle (GetCurrentCrosshairRef) */
    SKYRECOM_SKSE_HOOK_DATA_LOAD_SCRIPTS    = 29, /* 0x00699100 DataHandler::LoadScripts (kMessage_DataLoaded) */
    SKYRECOM_SKSE_HOOK_CAMERA_SET_STATE     = 30, /* 0x006533D0 TESCamera::SetState (OnPlayerCameraState) */
    SKYRECOM_SKSE_HOOK_ACTOR_WEAPON_SWING   = 31, /* 0x00780920 Actor WeaponSwing (OnActorAction) */
    SKYRECOM_SKSE_HOOK_ANIM_ACTION_DISPATCH = 32, /* 0x0077FBB0 IHandlerFunctorTable::Dispatch (OnActorAction) */
    SKYRECOM_SKSE_HOOK_VOICE_FILE_LOOKUP    = 33, /* 0x00653C50 DialogueVoice_OpenFile (Fuz Ro D-oh) */
    SKYRECOM_SKSE_HOOK_SUBTITLE_SHOW        = 34, /* 0x00892CE0 SubtitleManager::ShowSubtitle (Fuz Ro D-oh) */
    SKYRECOM_SKSE_HOOK_SUBTITLE_UPDATE      = 35, /* 0x00892AB0 SubtitleManager::Update (Fuz Ro D-oh) */
    SKYRECOM_SKSE_HOOK_PRE_RENDER           = 36, /* 0x00CAECB0 Main::DrawWorldAndUI entry (Pre-render HDT/NiOverride bone physics) */
    SKYRECOM_SKSE_HOOK_COUNT                = 37
} skyrecom_skse_hook_id_t;

typedef struct {
    recomp_func_t hooks[SKYRECOM_SKSE_HOOK_COUNT];
} skyrecom_skse_hooks_t;

typedef struct {
    recomp_func_t orig[SKYRECOM_SKSE_HOOK_COUNT];
    uint32_t      va[SKYRECOM_SKSE_HOOK_COUNT];
} skyrecom_skse_originals_t;

/* Register / unregister hook table from libskyrecom_skse.so */
int  skyrecom_skse_bridge_register(const skyrecom_skse_hooks_t* hooks);
void skyrecom_skse_bridge_unregister(void);

/* Query original (unhooked) AOT function pointers */
void skyrecom_skse_bridge_get_originals(skyrecom_skse_originals_t* out_orig);

/* Direct helper to invoke original AOT function by hook ID */
void skyrecom_skse_bridge_call_orig(skyrecom_skse_hook_id_t id);

/* Core runtime Adaptive Ultrawide Fix for Scaleform UI + 3D Camera Hor+ FOV (works with & without SKSE):
 * When enabled and screen aspect > 16:9 (any resolution: 1200x540, 1600x720, 2560x1080, 2712x1220, etc.):
 *   1. Remaps SM_NoBorder (3) -> SM_ShowAll (1) in BSScaleformManager::LoadMovie (0x00A60C80)
 *      so menus/HUD/subtitles never clip.
 *   2. Converts Vert- horizontal FOV to Hor+ in WorldSceneGraph::SetFOV (0x00B17960) for the main
 *      world, 1st-person, and RaceMenu cameras (preserving exact 16:9 vertical framing).
 *   3. Converts Vert- FOV to Hor+ in UI3DSceneManager::SetFOV (0x00895B90) for Main Menu 3D Logo,
 *      Loading Screen 3D models, and Inventory/Magic/Container/Crafting/Lockpicking 3D items. */
void     skyrecom_ui_set_ultrawide_fix(int enabled);
int      skyrecom_ui_get_ultrawide_fix(void);
void     skyrecom_ui_set_skyui_active(int active);
int      skyrecom_ui_is_skyui_active(void);
uint32_t skyrecom_ui_adapt_scale_mode(uint32_t orig_mode, uint32_t screen_w, uint32_t screen_h);
float    skyrecom_ui_adapt_fov_deg(float orig_fov, uint32_t screen_w, uint32_t screen_h);
float    skyrecom_ui_adapt_menu3d_fov_deg(float orig_fov, uint32_t screen_w, uint32_t screen_h);

/* In-game real-time QuickSave / QuickLoad (dispatched safely on Skyrim main thread in sub_00682400)
 * and real-time single-pass native FXAA toggle (0x012CFAA8 + ImageSpaceManager FXAA effect +0x4). */
void     skyrecom_request_quicksave(void);
void     skyrecom_request_quickload(void);
/* Menu shortcut toggle (1=Inventory, 2=Map, 3=Journal/Quests, 4=Magic, 5=Favorites,
 * 6=Journal/System(Esc), 7=Sleep/Wait(T), 8=TweenMenu/Back(Tab)) dispatched safely on Main thread */
void     skyrecom_request_menu_toggle(int menu_id);
int      skyrecom_set_live_fxaa(int enabled);
int      skyrecom_get_live_fxaa(void);
int      skyrecom_set_live_fps_limit(int fps);
int      skyrecom_get_live_fps_limit(void);

/* Optional RAM Saver (off by default on >4 GB; on by default on <=4 GB devices):
 * Safe cell-transition & idle-menu memory trim hook (never fires mid-combat/mid-frame). */
typedef void (*skyrecom_ram_saver_trim_cb_t)(int urgency);
void     skyrecom_set_ram_saver_enabled(int enabled);
int      skyrecom_get_ram_saver_enabled(void);
void     skyrecom_set_ram_saver_trim_cb(skyrecom_ram_saver_trim_cb_t cb);

#ifdef __cplusplus
}
#endif

#endif /* SKYRECOM_SKSE_BRIDGE_H */
