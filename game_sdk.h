#pragma once
#include <cstdint>

// ROB RUN offset sdk
// build 2026-12-04 (Steam update)  |  GameAssembly 0x8d89a00  |  PE ts 0x6b12e2a6
// unity 6000.3.18f1  |  dump 2026-12-04
//
// Values come from the pinned offset table generated out of dump.cs +
// script.json, or were read out of dump.cs by hand. Where the table has
// one, the trailing comment is that table's own provenance tag:
//   (name)    field name in dump.cs
//   (derived) arithmetic chain, verified live on the previous build; this build not re-launched
//   (dump)    script.json type-info slot
//   carried   NOT verified against this dump
//
// Values are inlined so this header stands alone. Rebuild it from a
// fresh dump rather than editing numbers here.
//
// read: rva -> qword at ga + rva = Il2CppClass*
//       field offset -> add to a pointer you hold

namespace rr {
namespace game {

struct vec3 { float x, y, z; };
struct vec4 { float x, y, z, w; };

namespace il2cpp {

constexpr std::uintptr_t dict_entries = 0x18;
constexpr std::uintptr_t entry_key = 0x8;
constexpr std::uintptr_t entry_value = 0x10;
constexpr std::uintptr_t arr_data = 0x20;
constexpr std::uintptr_t prim_value = 0x18;
constexpr std::uintptr_t str_len = 0x10;
constexpr std::uintptr_t str_chars = 0x14;
constexpr std::uintptr_t il2_statics = 0xB8;  // Il2CppClass::static_fields candidate (value not confirmed on this build)
constexpr std::uintptr_t list_items = 0x10;
constexpr std::uintptr_t list_size = 0x18;
constexpr std::uintptr_t arr_len = 0x18;
constexpr std::uintptr_t dict_buckets = 0x10;

} // namespace il2cpp

namespace ti {

constexpr std::uintptr_t battle_model_ti = 0x8265610;  // RVA - Il2CppClass* of BattleModel
constexpr std::uintptr_t character_model_ti = 0x825BEF0;  // RVA - Il2CppClass* of BattleCharacterModel
constexpr std::uintptr_t player_entity_ti = 0x818B1E8;  // RVA - Il2CppClass* of PlayerEntityModel
constexpr std::uintptr_t world_model_ti = 0x8247188;  // RVA - Il2CppClass* of WorldEntitiesModel
constexpr std::uintptr_t updater_ti = 0x8261D30;  // RVA - Il2CppClass* of BattleEntitiesUpdater
constexpr std::uintptr_t cmcore_ti = 0x81F00C8;  // RVA - Il2CppClass* of CinemachineCore
constexpr std::uintptr_t weapon_descs_ti = 0x823D250;  // Models.ReferencesProject.Descriptions.Weapon.WeaponDescriptions_TypeInfo = 0x823D250 (dump)
constexpr std::uintptr_t item_desc_ti = 0x82904C0;  // Models.ReferencesProject.Descriptions.Inventory.InventoryItemDescriptions_TypeInfo = 0x82904C0 (dump)
constexpr std::uintptr_t slot_ti = 0x82942E8;  // Models.Models.InventorySlot.InventorySlot_TypeInfo = 0x82942E8 (dump)
constexpr std::uintptr_t cham_ti = 0x81D1628;  // CharacterCustomizationView_TypeInfo
constexpr std::uintptr_t cham_mat_ti = 0x81F9110;  // UnityEngine.Material_TypeInfo
constexpr std::uintptr_t cham_skin_ti = 0x8270B00;  // UnityEngine.SkinnedMeshRenderer_TypeInfo
constexpr std::uintptr_t cham_mesh_ti = 0x82001C0;  // UnityEngine.Mesh_TypeInfo
constexpr std::uintptr_t cham_sex_ti = 0x81E0758;  // CharacterSexDescription_TypeInfo
constexpr std::uintptr_t rotin_ti = 0x8191CB0;  // RVA - Il2CppClass* of PlayerRotationInputModel (Game.Battle.EntityModel.Player): the look input a lobby reaches without BattleModel
// cham_res_ti had no resolvable symbol on the previous dump either; omitted.

} // namespace ti

namespace chain {

constexpr std::uintptr_t UnityEntry__game = 0x28;  // 0x28 - UnityEntry (MonoBehaviour) -> Game
constexpr std::uintptr_t Game__startGameProcessor = 0x98;  // 0x98 - Game -> StartGameProcessor
constexpr std::uintptr_t StartGameProcessor__gameModel = 0x10;  // 0x10 - StartGameProcessor -> GameModel
constexpr std::uintptr_t StartGameProcessor__screenManager = 0x20;  // 0x20 - StartGameProcessor -> ScreenManager
constexpr std::uintptr_t GameModel__battleModel = 0x10;  // 0x10 - GameModel -> BattleModel
constexpr std::uintptr_t ScreenManager__currentUpdater = 0x50;  // 0x50 - ScreenManager -> current IUpdater
constexpr std::uintptr_t BattleScreensUpdater__battleModel = 0x20;  // 0x20 - BattleScreensUpdater -> BattleModel
constexpr std::uintptr_t BattleUpdater__battleModel = 0xE0;  // 0xE0 - BattleUpdater -> BattleModel

} // namespace chain

namespace battle {

constexpr std::uintptr_t battle_entities = 0x90;  // BattleModel.BattleEntitiesModel = 0x90 (name)
constexpr std::uintptr_t battle_camera = 0x358;  // BattleModel.BattleCameraModel = 0x358 (name)
constexpr std::uintptr_t battle_input = 0x40;  // BattleModel.PlayerRotationInput = 0x40 (name)
constexpr std::uintptr_t battle_loc = 0x518;  // BattleModel.WorldEntitiesModel = 0x518 (derived)
constexpr std::uintptr_t battle_slots = 0x4D0;  // BattleModel.BattleCharacterSlotsModel = 0x4D0 (derived)
constexpr std::uintptr_t slot_by_ent = 0x10;  // BattleCharacterSlotsModel._slots = 0x10 (derived)
constexpr std::uintptr_t slot_ents = 0x10;  // BattleCharacterSlotsModel._slots = 0x10 (derived)
constexpr std::uintptr_t slot_data = 0x10;  // BattleCharacterSlotModel._data = 0x10 (name)
constexpr std::uintptr_t slot_nick = 0x20;  // BattleCharacterSlotModel.Nickname = 0x20 (string, dump 2026-12-01)
constexpr std::uintptr_t slot_pub = 0x38;  // BattleCharacterSlotData.EOSProductUserId = 0x38 (name)
constexpr std::uintptr_t battle_party = 0x448;
constexpr std::uintptr_t loc_desc = 0x10;
constexpr std::uintptr_t loc_sector = 0x18;
constexpr std::uintptr_t party_list = 0x18;
constexpr std::uintptr_t party_by_ent = 0x18;
constexpr std::uintptr_t party_members = 0x18;
constexpr std::uintptr_t global_party = 0xC8;
constexpr std::uintptr_t ui_party_members = 0x38;
constexpr std::uintptr_t battle_shot_auto = 0x1F8;
constexpr std::uintptr_t battle_shot_single = 0x200;
constexpr std::uintptr_t player = 0xD0;
constexpr std::uintptr_t battle_characters = 0x18;
constexpr std::uintptr_t player_server = 0x20;

} // namespace battle

namespace ents {

constexpr std::uintptr_t world_entities = 0x60;  // BattleEntitiesModel._worldEntitiesModel = 0x60 (name)
constexpr std::uintptr_t updater_battle = 0x70;  // BattleEntitiesUpdater._battleModel = 0x70 (name)
constexpr std::uintptr_t view_updaters = 0x110;  // BattleEntitiesUpdater._characterEntityViews = 0x110 (derived)
constexpr std::uintptr_t ents_models = 0x50;  // BattleEntitiesModel._models = 0x50 (name)
constexpr std::uintptr_t not_spawned_chars = 0x10;  // WorldEntitiesModel._notSpawnedBattleCharacters = 0x10 (dump 2026-12-03)
constexpr std::uintptr_t replicated = 0x60;
constexpr std::uintptr_t repl_pos = 0x10;
constexpr std::uintptr_t entity_client = 0x20;
constexpr std::uintptr_t client_set_move = 0x30;
constexpr std::uintptr_t set_move_x = 0x10;

} // namespace ents

namespace ch {

constexpr std::uintptr_t bc_vehicle = 0x1D0;  // BattleCharacterModel.InVehicleModel = 0x1D0 (name)
constexpr std::uintptr_t char_private = 0x10;
constexpr std::uintptr_t priv_ctrl = 0x2D8;
constexpr std::uintptr_t private_random = 0x218;
constexpr std::uintptr_t private_spread = 0x220;
constexpr std::uintptr_t char_last_pos = 0x68;  // BattleCharacterModel.LastPositionModel = 0x68 (dump 2026-12-03)
constexpr std::uintptr_t char_shot_args = 0xF8;
constexpr std::uintptr_t shot_args_pos = 0x10;
constexpr std::uintptr_t shot_args_dir = 0x18;
constexpr std::uintptr_t char_shot_interp = 0x108;
constexpr std::uintptr_t interp_pos = 0x10;
constexpr std::uintptr_t interp_look = 0x1C;
constexpr std::uintptr_t char_id = 0x38;
constexpr std::uintptr_t char_data = 0x40;
constexpr std::uintptr_t char_cfg = 0x48;
constexpr std::uintptr_t data_common = 0x20;
constexpr std::uintptr_t common_role = 0x20;
constexpr std::uintptr_t cfg_physics = 0x18;
constexpr std::uintptr_t stand_len = 0x1C;
constexpr std::uintptr_t item_in_hands = 0x170;
constexpr std::uintptr_t bc_sprint = 0x148;
constexpr std::uintptr_t bc_click = 0x1C8;
constexpr std::uintptr_t bc_reload = 0x158;
constexpr std::uintptr_t bc_crouch = 0x160;
constexpr std::uintptr_t bc_armor = 0x1B8;
constexpr std::uintptr_t bc_arrest = 0x258;
constexpr std::uintptr_t bc_melee = 0x290;
constexpr std::uintptr_t bc_knock = 0x2A0;
constexpr std::uintptr_t head_pos = 0xE8;
constexpr std::uintptr_t movement_view = 0x20;
constexpr std::uintptr_t move_transform = 0x20;

} // namespace ch

namespace cam {

constexpr std::uintptr_t cam_pos = 0x10;
constexpr std::uintptr_t cam_fwd = 0x3C;
constexpr std::uintptr_t cam_right = 0x48;
constexpr std::uintptr_t cam_up = 0x54;
constexpr std::uintptr_t cmcore_inst = 0x8;
constexpr std::uintptr_t cmcore_brains = 0x10;
constexpr std::uintptr_t brain_cam = 0x50;
constexpr std::uintptr_t cam_fov = 0x170;

} // namespace cam

namespace input {

constexpr std::uintptr_t input_look = 0x10;  // PlayerRotationInputModel._yaw (+ _pitch 0x10) = 0x10 (derived)
constexpr std::uintptr_t shot_look = 0x20;
constexpr std::uintptr_t input_look_changed = 0x32;
constexpr std::uintptr_t input_shot_look = 0x38;

} // namespace input

namespace weapon {

constexpr std::uintptr_t recoil_upd = 0xB2F0E0;  // Game.Battle.Entities.Player.Recoil.SpriteRecoilModelUpdater.Update = 0xB2F0E0 (dump)
constexpr std::uintptr_t random_seed = 0x10;
constexpr std::uintptr_t spread_radius = 0x14;
constexpr std::uintptr_t spread_off_x = 0x20;
constexpr std::uintptr_t spread_off_y = 0x24;
constexpr std::uintptr_t spread_state = 0x18;
constexpr std::uintptr_t state_min = 0x10;
constexpr std::uintptr_t state_max = 0x14;
constexpr std::uintptr_t item_weapon_fn = 0x50;
constexpr std::uintptr_t weapon_spread_fn = 0x70;
constexpr std::uintptr_t spread_value = 0x20;
constexpr std::uintptr_t shot_inc = 0x40;
constexpr std::uintptr_t tick_dec = 0x44;
constexpr std::uintptr_t weapon_shot_cd = 0x20;
constexpr std::uintptr_t look_skip = 0xA8EED6;
constexpr std::uintptr_t shot_store_manual = 0xA8F03D;
constexpr std::uintptr_t shot_store_auto = 0xA80307;
constexpr std::uintptr_t shot_cur_xy_manual = 0xA8F000;
constexpr std::uintptr_t shot_cur_z_manual = 0xA8F009;
constexpr std::uintptr_t shot_prev_xy_manual = 0xA8F012;
constexpr std::uintptr_t shot_prev_z_manual = 0xA8F01B;
constexpr std::uintptr_t shot_cur_xy_auto = 0xA802C1;
constexpr std::uintptr_t shot_cur_z_auto = 0xA802CA;
constexpr std::uintptr_t shot_prev_xy_auto = 0xA802D3;
constexpr std::uintptr_t shot_prev_z_auto = 0xA802DC;
constexpr std::uintptr_t spread_fn = 0x432EEA0;
constexpr std::uintptr_t spread_mul_x = 0x432F034;
constexpr std::uintptr_t spread_mul_y = 0x432F062;
constexpr std::uintptr_t desc_type = 0x20;
constexpr std::uintptr_t desc_rarity = 0x30;
constexpr std::uintptr_t desc_ammo_fn = 0x68;
constexpr std::uintptr_t desc_price_fn = 0x78;
constexpr std::uintptr_t desc_sell_fn = 0x80;
constexpr std::uintptr_t delegate_target = 0x20;

} // namespace weapon

namespace world {

constexpr std::uintptr_t w_containers = 0x20;  // WorldEntitiesModel._containers = 0x20 (name)
constexpr std::uintptr_t w_cars = 0x60;  // WorldEntitiesModel._cars = 0x60 (name)
constexpr std::uintptr_t c_pos = 0x28;  // ContainerModel.PositionModel = 0x28 (name)
constexpr std::uintptr_t w_loots = 0x38;  // WorldEntitiesModel._loots = 0x38 (name)
constexpr std::uintptr_t w_vloots = 0x40;  // WorldEntitiesModel._vehicleLoots = 0x40 (name)
constexpr std::uintptr_t w_vehicles = 0x58;
constexpr std::uintptr_t car_desc = 0x78;
constexpr std::uintptr_t w_static_loot = 0x98;
constexpr std::uintptr_t w_random_loot = 0xA0;
constexpr std::uintptr_t w_cargos = 0xC8;
constexpr std::uintptr_t w_safes = 0x110;
constexpr std::uintptr_t w_container_inv = 0x168;
constexpr std::uintptr_t w_grenades = 0x1A0;
constexpr std::uintptr_t w_events = 0x260;
constexpr std::uintptr_t w_cash = 0x268;
constexpr std::uintptr_t c_desc = 0x18;
constexpr std::uintptr_t c_unlock = 0x30;
constexpr std::uintptr_t c_empty = 0x38;
constexpr std::uintptr_t c_drill = 0x40;
constexpr std::uintptr_t c_inv_id = 0x24;
constexpr std::uintptr_t cinv_inventory = 0x18;
constexpr std::uintptr_t veh_transform = 0x28;
constexpr std::uintptr_t veh_owner = 0x40;
constexpr std::uintptr_t veh_role = 0x50;
constexpr std::uintptr_t veh_cargo = 0xE8;
constexpr std::uintptr_t veh_trunk = 0x110;
constexpr std::uintptr_t veh_type = 0x118;
constexpr std::uintptr_t veh_unowned = 0x90;
constexpr std::uintptr_t veh_rented = 0x120;
constexpr std::uintptr_t owner_pub = 0x10;
constexpr std::uintptr_t w_vtrunks = 0xC0;
constexpr std::uintptr_t w_storage_by_inv = 0x3A8;
constexpr std::uintptr_t w_storage_inv = 0x130;
constexpr std::uintptr_t w_plot_by_inv = 0x3B0;
constexpr std::uintptr_t w_plot_inv = 0x138;
constexpr std::uintptr_t w_shelvings = 0x148;
constexpr std::uintptr_t w_loot_inv = 0x160;
constexpr std::uintptr_t w_vloot_inv = 0x170;
constexpr std::uintptr_t w_furn = 0x220;
constexpr std::uintptr_t w_furn_inv = 0x228;
constexpr std::uintptr_t w_bloot = 0x238;
constexpr std::uintptr_t w_bloot_inv = 0x240;
constexpr std::uintptr_t loot_tr = 0x20;
constexpr std::uintptr_t loot_role = 0x38;
constexpr std::uintptr_t tr_x = 0x10;
constexpr std::uintptr_t tr_y = 0x18;
constexpr std::uintptr_t tr_z = 0x20;

} // namespace world

namespace inv {

constexpr std::uintptr_t inv_ent = 0x10;
constexpr std::uintptr_t arr_state = 0x10;
constexpr std::uintptr_t item_wrap = 0x10;
constexpr std::uintptr_t item_data = 0x10;
constexpr std::uintptr_t ident_id = 0x10;
constexpr std::uintptr_t im_slots = 0x18;
constexpr std::uintptr_t ism_item = 0x18;
constexpr std::uintptr_t isi_data = 0x10;
constexpr std::uintptr_t desc_stack = 0x34;
constexpr std::uintptr_t desc_dur = 0x90;
constexpr std::uintptr_t desc_has_dur = 0x94;
constexpr std::uintptr_t ammo_base = 0x20;
constexpr std::uintptr_t ammo_mod_fn = 0x28;
constexpr std::uintptr_t isp_mod = 0x20;
constexpr std::uintptr_t dc_mod = 0x10;
constexpr std::uintptr_t dc_ammo = 0x38;

} // namespace inv

namespace rnd {

// Unity methods re-pointed by name against dump-2026-12-03. These are reference
// values only; the compiled chams path uses its own verified subset in chams.cpp.
constexpr std::uintptr_t rend_get_mats = 0x627E730;  // Renderer.get_materials
constexpr std::uintptr_t rend_set_mats = 0x6280D60;  // Renderer.set_materials
constexpr std::uintptr_t rend_set_shared = 0x6280D60;  // Renderer.set_sharedMaterials
constexpr std::uintptr_t mat_set_color = 0x629C4F0;  // Material.SetColor(int nameID, Color)
constexpr std::uintptr_t mat_set_shader = 0x62A0F10;  // Material.set_shader
constexpr std::uintptr_t shader_find = 0x6283B90;  // Shader.Find(string)
constexpr std::uintptr_t mat_get_shader = 0x62A0510;  // Material.get_shader
constexpr std::uintptr_t mat_set_int = 0x629D480;  // Material.SetInt(string,int)
constexpr std::uintptr_t mat_set_color_name = 0x629C5B0;  // Material.SetColor(string,Color)
constexpr std::uintptr_t rend_bounds = 0x627FAE0;  // Renderer.get_bounds
constexpr std::uintptr_t rend_enabled = 0x6280920;  // Renderer.set_enabled
constexpr std::uintptr_t skin_bake = 0x62B6C20;  // SkinnedMeshRenderer.BakeMesh(Mesh)
constexpr std::uintptr_t skin_root = 0x62B7880;  // SkinnedMeshRenderer.get_rootBone
constexpr std::uintptr_t mesh_ctor = 0x62B4A80;  // Mesh..ctor()
constexpr std::uintptr_t mesh_readable = 0x62B5280;  // Mesh.get_isReadable
constexpr std::uintptr_t mesh_vcount = 0x62B58E0;  // Mesh.get_vertexCount
constexpr std::uintptr_t mesh_vstride = 0x62AB810;  // Mesh.GetVertexBufferStride(int)
constexpr std::uintptr_t mesh_vptr = 0x62A9130;  // Mesh.GetNativeVertexBufferPtr(int)
constexpr std::uintptr_t mesh_iptr = 0x62A9070;  // Mesh.GetNativeIndexBufferPtr()
constexpr std::uintptr_t mesh_iformat = 0x62B5140;  // Mesh.get_indexFormat
constexpr std::uintptr_t mesh_icount = 0x62A73F0;  // Mesh.GetIndexCount(int)
constexpr std::uintptr_t comp_transform = 0x62EAC50;  // Component.get_transform
constexpr std::uintptr_t trs_matrix = 0x633DA00;  // Transform.get_localToWorldMatrix
constexpr std::uintptr_t tr_hier = 0x28;
constexpr std::uintptr_t bone_idx = 0x30;
constexpr std::uintptr_t hier_list = 0x18;
constexpr std::uintptr_t hier_par = 0x20;
constexpr std::uintptr_t trs_size = 0x30;
constexpr std::uintptr_t hier_ptrs = 0x30;
constexpr std::uintptr_t hier_cnt = 0x28;

} // namespace rnd

namespace cust {

constexpr std::uintptr_t view_custom = 0xB8;
constexpr std::uintptr_t cust_lods = 0x20;
constexpr std::uintptr_t lod_beard = 0x20;
constexpr std::uintptr_t lod_brows = 0x28;
constexpr std::uintptr_t lod_lashes = 0x30;
constexpr std::uintptr_t lod_body = 0x38;
constexpr std::uintptr_t lod_hair = 0x40;
constexpr std::uintptr_t lod_bald = 0x50;
constexpr std::uintptr_t lod_bristle = 0x68;
constexpr std::uintptr_t lod_head = 0x80;
constexpr std::uintptr_t lod_strap = 0x88;
constexpr std::uintptr_t lod_bag = 0x90;
constexpr std::uintptr_t lod_mask = 0xA0;
constexpr std::uintptr_t cust_body_mats = 0x88;
constexpr std::uintptr_t cust_head_mat = 0xA8;
constexpr std::uintptr_t cust_hair_mats = 0x90;
constexpr std::uintptr_t cust_bald_mat = 0x98;
constexpr std::uintptr_t cust_bristle_mat = 0xA0;
constexpr std::uintptr_t cust_brows_mat = 0x78;
constexpr std::uintptr_t cham_mat = 0x88;
constexpr std::uintptr_t cham_ctor = 0x629F7F0;  // Material..ctor(Shader)
constexpr std::uintptr_t cham_shared = 0x6280D60;  // Renderer.set_sharedMaterials
constexpr std::uintptr_t cham_beard = 0x10;
constexpr std::uintptr_t cham_bald_r = 0x58;
constexpr std::uintptr_t cham_bristle_r = 0x70;
constexpr std::uintptr_t cham_custom = 0x364D770;  // CharacterCustomizationView.Customize
constexpr std::uintptr_t cham_model = 0xD8;
constexpr std::uintptr_t cham_color = 0xD0;
// cham_upd / cham_queue had no symbol on either dump; omitted instead of keeping
// misleading old addresses.

} // namespace cust

namespace module {

constexpr std::uintptr_t gc_nsects = 0x0;  // GC section count RVA - carried, stale in this build, unused (flat region scan)
constexpr std::uintptr_t gc_sects = 0x0;  // GC section table RVA - carried, stale in this build, unused (flat region scan)
constexpr std::uintptr_t gc_max_sects = 0x14000;  // sanity limit on the GC section count, not an RVA
constexpr std::uintptr_t peb_ldr = 0x18;  // PEB+0x18 -> Ldr, structure offset (not an RVA)
constexpr std::uintptr_t ldr_list = 0x20;  // Ldr -> InLoadOrderModuleList, structure offset (not an RVA)
constexpr std::uintptr_t mod_base = 0x20;
constexpr std::uintptr_t mod_size = 0x30;
constexpr std::uintptr_t mod_name_len = 0x48;
constexpr std::uintptr_t mod_name = 0x50;

} // namespace module

namespace build {

constexpr std::uintptr_t gameassembly_size = 0x8d89a00;  // 0x8d89a00
constexpr std::uintptr_t unityplayer_size = 0x23205a8;  // 0x23205a8
constexpr std::uintptr_t code_registration = 0x690d540;  // Confirmed by offline dump of installed build 27148287
constexpr std::uintptr_t metadata_registration = 0x78795e0;  // Confirmed by offline dump of installed build 27148287

} // namespace build

namespace misc {

constexpr std::uintptr_t slots = 0x4D0;  // BattleModel.BattleCharacterSlotsModel = 0x4D0 (derived)
constexpr std::uintptr_t entry_size = 0x18;
constexpr std::uintptr_t updater_global = 0x78;
constexpr std::uintptr_t view_content = 0xA8;
constexpr std::uintptr_t content_value = 0x18;
constexpr std::uintptr_t cached_ptr = 0x10;
constexpr std::uintptr_t enum_list = 0x10;
constexpr std::uintptr_t ko_phase = 0x18;
constexpr std::uintptr_t ko_end = 0x10;
constexpr std::uintptr_t ko_surrender = 0x70;
constexpr std::uintptr_t cr_down = 0x10;
constexpr std::uintptr_t wr_state = 0x10;
constexpr std::uintptr_t mel_hit = 0x10;
constexpr std::uintptr_t rdm_models = 0x10;
constexpr std::uintptr_t dm_value = 0x10;
constexpr std::uintptr_t pm_data = 0x10;
constexpr std::uintptr_t lo_taken = 0x10;
constexpr std::uintptr_t slo_desc = 0x18;
constexpr std::uintptr_t rlo_item = 0x18;
constexpr std::uintptr_t rlo_desc = 0x20;
constexpr std::uintptr_t slod_fn = 0x28;
constexpr std::uintptr_t slod_pos = 0x30;
constexpr std::uintptr_t rlod_pos = 0x24;
constexpr std::uintptr_t loid_item_fn = 0x20;
constexpr std::uintptr_t loid_count = 0x28;
constexpr std::uintptr_t loid_dur = 0x2C;
constexpr std::uintptr_t li_name = 0x18;
constexpr std::uintptr_t li_inv = 0x30;
constexpr std::uintptr_t vl_tr = 0x20;
constexpr std::uintptr_t vli_inv = 0x18;
constexpr std::uintptr_t vli_nick = 0x30;
constexpr std::uintptr_t vt_inv = 0x20;
constexpr std::uintptr_t vt_nick = 0x40;
constexpr std::uintptr_t lcd_cd_fn = 0x28;
constexpr std::uintptr_t lcd_pos = 0x30;
constexpr std::uintptr_t sb_desc = 0x20;
constexpr std::uintptr_t sb_empty = 0x38;
constexpr std::uintptr_t sbi_inv = 0x18;
constexpr std::uintptr_t lsd_pos = 0x34;
constexpr std::uintptr_t lsd_desc = 0x18;
constexpr std::uintptr_t pc_pos = 0x38;
constexpr std::uintptr_t pc_empty = 0x40;
constexpr std::uintptr_t pci_inv = 0x18;
constexpr std::uintptr_t sh_desc = 0x18;
constexpr std::uintptr_t sh_cargo = 0x20;
constexpr std::uintptr_t lshd_pos = 0x20;
constexpr std::uintptr_t lshd_desc = 0x18;
constexpr std::uintptr_t cim_slots = 0x10;
constexpr std::uintptr_t cis_cargo = 0x10;
constexpr std::uintptr_t cd_desc = 0x20;
constexpr std::uintptr_t cdsc_rare = 0x20;
constexpr std::uintptr_t fl_pos = 0x18;
constexpr std::uintptr_t fl_fid = 0x50;
constexpr std::uintptr_t sp_x = 0x10;
constexpr std::uintptr_t sp_y = 0x18;
constexpr std::uintptr_t sp_z = 0x20;
constexpr std::uintptr_t fli_name = 0x18;
constexpr std::uintptr_t fli_pages = 0x28;
constexpr std::uintptr_t ipm_inv = 0x20;
constexpr std::uintptr_t bl_desc = 0x10;
constexpr std::uintptr_t blod_ids = 0x10;
constexpr std::uintptr_t blod_pos = 0x18;
constexpr std::uintptr_t blei_inv = 0x14;
constexpr std::uintptr_t bli_pages = 0x20;
constexpr std::uintptr_t bli_nick = 0x38;
constexpr std::uintptr_t bli_desc = 0x18;

} // namespace misc

// ------------------------------------------------ dumped extras
// not in the pinned table: read directly out of dump.cs, line cited

namespace charcm { // dump.cs:196168 BattleCharacterModel
constexpr std::uintptr_t id = 0x38;  // <Id> int
constexpr std::uintptr_t config = 0x48;  // <Config> BattleCharacterConfig
constexpr std::uintptr_t transform = 0x58;  // <Transform> ITransformModel
constexpr std::uintptr_t replicated = 0x60;  // <ReplicatedTransform>
constexpr std::uintptr_t shot_args = 0xF8;  // <ShotArgsModel>
constexpr std::uintptr_t shot_result = 0x100;  // <ShotResultModel>
constexpr std::uintptr_t shot_interp = 0x108;  // <ShotInterpolationModel>
constexpr std::uintptr_t hitbox = 0x120;  // <HitBoxAccess> IHitBoxAccessModel
constexpr std::uintptr_t skeleton = 0x138;  // <SkeletonModel>
constexpr std::uintptr_t weapon = 0x150;  // <Weapon> IWeaponModel
constexpr std::uintptr_t weapon_reload = 0x158;  // <WeaponReload>
constexpr std::uintptr_t armor = 0x1B8;  // <HasArmor> bool
constexpr std::uintptr_t click_tick = 0x1C8;  // <WeaponClickTickIndex> int
constexpr std::uintptr_t customization = 0x238;  // <CustomizationModel> ICustomizationModel
constexpr std::uintptr_t custom_version = 0x240;  // <CustomizationVersionModel>
} // namespace charcm

namespace skel { // dump.cs:158037 SkeletonModel
constexpr std::uintptr_t cfg = 0x10;  // _skeletonDescription
constexpr std::uintptr_t bones = 0x18;  // _bonesData float[]
} // namespace skel

namespace skelcfg { // dump.cs:112762 SkeletonConfig
constexpr std::uintptr_t count = 0x10;  // BonesCount
constexpr std::uintptr_t data_size = 0x14;  // BoneDataSize
constexpr std::uintptr_t pos_off = 0x18;  // BoneDataLocalPositionOrientationOffset
constexpr std::uintptr_t quat_off = 0x1C;  // BoneDataModelOrientationOffset
constexpr std::uintptr_t len_off = 0x20;  // BoneDataLengthOffset
constexpr std::uintptr_t hierarchy = 0x28;  // BonesHierarchyData int[]
constexpr std::uintptr_t max_children = 0x30;  // BonesHierarchyMaxChildrenCount
constexpr std::uintptr_t root = 0x34;  // RootIndex
constexpr std::uintptr_t legs = 0x38;  // LegsIndex
constexpr std::uintptr_t spine2 = 0x3C;  // Spine2Index
constexpr std::uintptr_t spine3 = 0x40;  // Spine3Index
constexpr std::uintptr_t neck = 0x44;  // NeckIndex
constexpr std::uintptr_t head1 = 0x48;  // Head1Index
constexpr std::uintptr_t head2 = 0x4C;  // Head2Index
} // namespace skelcfg

namespace trn { // dump.cs:156120 TransformModel
constexpr std::uintptr_t x = 0x10;  // _x IPrimitiveData<float>
constexpr std::uintptr_t y = 0x18;  // _y
constexpr std::uintptr_t z = 0x20;  // _z
constexpr std::uintptr_t rx = 0x28;  // _rx
constexpr std::uintptr_t ry = 0x30;  // _ry
constexpr std::uintptr_t rz = 0x38;  // _rz
} // namespace trn

namespace cust_data { // dump.cs:214979 CustomizationData
constexpr std::uintptr_t model_data = 0x10;  // CustomizationModel._customizationData
constexpr std::uintptr_t sex = 0x20;  // Sex
constexpr std::uintptr_t beard = 0x28;  // Beard
constexpr std::uintptr_t body = 0x30;  // Body
constexpr std::uintptr_t hair = 0x38;  // Hair
constexpr std::uintptr_t head = 0x40;  // Head
constexpr std::uintptr_t hair_color = 0x48;  // HairColor
constexpr std::uintptr_t hair_color2 = 0x50;  // HairExtraColor
constexpr std::uintptr_t brows_color = 0x58;  // EyebrowsColor
constexpr std::uintptr_t beard_color = 0x60;  // BeardColor
constexpr std::uintptr_t beard_color2 = 0x68;  // BeardExtraColor
constexpr std::uintptr_t skin_color = 0x70;  // SkinColor
constexpr std::uintptr_t bag = 0x78;  // Bag
constexpr std::uintptr_t mask = 0x80;  // Mask
constexpr std::uintptr_t eye_color = 0x88;  // EyeColor
constexpr std::uintptr_t mark = 0x90;  // Mark
constexpr std::uintptr_t keychain = 0x98;  // Keychain
constexpr std::uintptr_t tattoo = 0xA0;  // Tattoo
constexpr std::uintptr_t tattoo_grade = 0xA8;  // TattooGrade
constexpr std::uintptr_t f_body = 0xB0;  // FBody
constexpr std::uintptr_t f_hair = 0xB8;  // FHair
constexpr std::uintptr_t f_head = 0xC0;  // FHead
constexpr std::uintptr_t f_hair_color = 0xC8;  // FHairColor
constexpr std::uintptr_t f_hair_color2 = 0xD0;  // FHairExtraColor
constexpr std::uintptr_t f_brows_color = 0xD8;  // FEyebrowsColor
constexpr std::uintptr_t f_skin_color = 0xE0;  // FSkinColor
constexpr std::uintptr_t f_bag = 0xE8;  // FBag
constexpr std::uintptr_t f_mask = 0xF0;  // FMask
constexpr std::uintptr_t f_eye_color = 0xF8;  // FEyeColor
constexpr std::uintptr_t f_makeup = 0x100;  // FMakeup
constexpr std::uintptr_t f_makeup_eye = 0x108;  // FMakeupEyeColor
constexpr std::uintptr_t f_makeup_lip = 0x110;  // FMakeupLipColor
constexpr std::uintptr_t f_mark = 0x118;  // FMark
constexpr std::uintptr_t f_keychain = 0x120;  // FKeychain
constexpr std::uintptr_t f_tattoo = 0x128;  // FTattoo
constexpr std::uintptr_t f_tattoo_grade = 0x130;  // FTattooGrade
constexpr std::uintptr_t show_mask = 0x138;  // IsShowMaskEnabled
} // namespace cust_data

namespace cust_view { // dump.cs:485261 CharacterCustomizationView
constexpr std::uintptr_t color_model = 0xD0;  // _customizationColorModel
constexpr std::uintptr_t col_skin = 0x10;
constexpr std::uintptr_t col_hair = 0x20;
constexpr std::uintptr_t col_eyes = 0x120;
constexpr std::uintptr_t col_lips = 0x130;
} // namespace cust_view

} // namespace game
} // namespace rr

// ------------------------------------------------ carried keys
// Re-dumped 2026-12-04 from GameAssembly 0x8d89a00 / PE ts 0x6b12e2a6.
// Re-read from that dump: the nine type-info slots, recoil_upd and the field
// offsets that moved with this update. The remaining classes the chains walk
// were diffed old-vs-new and kept where their layout matched exactly.
// These keys have no source in it (instruction-site addresses and the
// material/mesh/customization wrappers found by hand):
//
//   gc_nsects gc_sects il2_statics look_skip shot_cur_xy_auto shot_cur_xy_manual shot_cur_z_auto 
//   shot_cur_z_manual shot_prev_xy_auto shot_prev_xy_manual shot_prev_z_auto shot_prev_z_manual 
//   shot_store_auto shot_store_manual spread_fn spread_mul_x spread_mul_y 
//
// They keep their previous values; treat them as unverified on this build.
