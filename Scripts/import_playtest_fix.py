# Imports the Blender assets made after the first playtest:
#   SourceArt/NewD/ModelBody.fbx + ModelTail.fbx (tuna split by blender_split_fish_tail.py) -> SM_TunaModel / SM_TunaModelTail (M_TunaModel)
#   SourceArt/HandNet/SM_HandNet.fbx (blender_make_handnet.py) -> /Game/Abyss/Diver/SM_HandNet
import os
import unreal

eal = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
PROJ = unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())


def opts(nanite):
    o = unreal.FbxImportUI()
    o.set_editor_property("import_mesh", True)
    o.set_editor_property("import_as_skeletal", False)
    o.set_editor_property("import_materials", False)
    o.set_editor_property("import_textures", False)
    o.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    sm = o.get_editor_property("static_mesh_import_data")
    sm.set_editor_property("combine_meshes", True)
    sm.set_editor_property("generate_lightmap_u_vs", False)
    sm.set_editor_property("auto_generate_collision", False)
    try:
        sm.set_editor_property("build_nanite", nanite)
    except Exception:
        pass
    return o


def run(path, dest, name, o):
    t = unreal.AssetImportTask()
    t.set_editor_property("filename", os.path.normpath(path))
    t.set_editor_property("destination_path", dest)
    t.set_editor_property("destination_name", name)
    t.set_editor_property("automated", True)
    t.set_editor_property("replace_existing", True)
    t.set_editor_property("save", True)
    t.set_editor_property("options", o)
    tools.import_asset_tasks([t])
    return eal.load_asset(dest + "/" + name)


mat = eal.load_asset("/Game/Abyss/Fish/M_TunaModel")
for fbx, name in (("ModelBody.fbx", "SM_TunaModel"), ("ModelTail.fbx", "SM_TunaModelTail")):
    m = run(os.path.join(PROJ, "SourceArt", "NewD", fbx), "/Game/Abyss/Fish", name, opts(True))
    if m and mat:
        for i in range(len(m.get_editor_property("static_materials"))):
            m.set_material(i, mat)
        eal.save_loaded_asset(m)
    unreal.log("PLAYTEST imported %s: %s bounds %s" % (name, bool(m), m.get_bounds().box_extent if m else None))

n = run(os.path.join(PROJ, "SourceArt", "HandNet", "SM_HandNet.fbx"), "/Game/Abyss/Diver", "SM_HandNet", opts(False))
unreal.log("PLAYTEST imported SM_HandNet: %s %s" % (bool(n), n.get_bounds().box_extent if n else None))
