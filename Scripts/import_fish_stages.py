# Imports the fish-stage pictures (steak raw/cooked/burnt, slice, poached per fish; stew broth stages; kelp/greens
# as they simmer) from SourceArt/Food/ui to /Game/Abyss/UI (T_<name without UI_>), UI texture settings.
import os
import unreal

tools = unreal.AssetToolsHelpers.get_asset_tools()
eal = unreal.EditorAssetLibrary
SRC = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()), "SourceArt", "Food", "ui")
NAMES = ["Broth_0_Water", "Broth_1_Kelp", "Broth_2_Ready", "Broth_3_Over", "Greens_Wilted", "Kelp_Fresh", "Kelp_Soft"]
for f in range(3):
    NAMES += ["Steak_%d_Raw" % f, "Steak_%d_Cooked" % f, "Steak_%d_Burnt" % f, "Slice_%d" % f, "Poach_%d" % f]
for n in NAMES:
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", os.path.join(SRC, "UI_%s.png" % n))
    t.set_editor_property("destination_path", "/Game/Abyss/UI")
    t.set_editor_property("destination_name", "T_" + n)
    t.set_editor_property("automated", True)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("save", True)
    tools.import_asset_tasks([t])
    tex = eal.load_asset("/Game/Abyss/UI/T_" + n)
    if tex:
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_EDITOR_ICON)
        tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
        tex.set_editor_property("never_stream", True)
        eal.save_loaded_asset(tex)
    unreal.log("[AbyssSetup] stage %s ok=%s" % (n, tex is not None))
