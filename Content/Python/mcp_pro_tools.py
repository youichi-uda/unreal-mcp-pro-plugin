"""Unreal MCP Pro - editor-side Python implementations.

The C++ plugin calls dispatch(tool_name, base64_json_params) through the
PythonScriptPlugin. Each tool returns a dict; dispatch prints exactly one
marker line that the C++ side parses:

    __MCP_RESULT__{...json...}   on success
    __MCP_ERROR__{"error": ...}  on failure (the MCP client sees isError)

Only tools whose editor APIs are impractical from C++ (version-dependent
signatures, editor-only scripting controllers) live here.
"""

import base64
import json
import traceback

import unreal

TOOLS = {}


class ToolError(Exception):
    """An expected failure with a user-facing message."""


def tool(fn):
    TOOLS[fn.__name__] = fn
    return fn


def dispatch(name, params_b64):
    try:
        params = json.loads(base64.b64decode(params_b64).decode("utf-8")) if params_b64 else {}
        fn = TOOLS.get(name)
        if fn is None:
            raise ToolError("No Python implementation for '%s'" % name)
        result = fn(params or {})
        if result is None:
            result = {}
        print("__MCP_RESULT__" + json.dumps(result, default=str))
    except ToolError as e:
        print("__MCP_ERROR__" + json.dumps({"error": str(e)}))
    except Exception as e:  # unexpected: include the traceback for diagnosis
        print("__MCP_ERROR__" + json.dumps({
            "error": "%s: %s" % (type(e).__name__, e),
            "traceback": traceback.format_exc(),
        }))


# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------

def _require(params, key):
    value = params.get(key)
    if value in (None, ""):
        raise ToolError("'%s' is required" % key)
    return value


def _load(path, cls=None, what="Asset"):
    obj = unreal.load_asset(path)
    if obj is None:
        raise ToolError("%s not found: %s" % (what, path))
    if cls is not None and not isinstance(obj, cls):
        raise ToolError("%s is a %s, expected %s" % (path, obj.get_class().get_name(), cls.__name__))
    return obj


def _folder_of(asset):
    pkg = asset.get_outermost().get_name() if hasattr(asset, "get_outermost") else asset.get_path_name().split(".")[0]
    return pkg.rsplit("/", 1)[0]


def _create_or_load(name, folder, cls, factory):
    path = "%s/%s" % (folder, name)
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        existing = unreal.load_asset(path)
        if isinstance(existing, cls):
            return existing, False
        raise ToolError("%s already exists and is not a %s" % (path, cls.__name__))
    asset = unreal.AssetToolsHelpers.get_asset_tools().create_asset(name, folder, cls, factory)
    if asset is None:
        raise ToolError("Failed to create %s at %s" % (cls.__name__, path))
    return asset, True


def _skeletal_mesh_for(path):
    """Accept a SkeletalMesh path, or a Skeleton path (resolved to a mesh that uses it)."""
    obj = _load(path)
    if isinstance(obj, unreal.SkeletalMesh):
        return obj
    if not isinstance(obj, unreal.Skeleton):
        raise ToolError("%s is neither a SkeletalMesh nor a Skeleton" % path)

    skeleton_path = obj.get_path_name()
    registry = unreal.AssetRegistryHelpers.get_asset_registry()
    mesh_filter = unreal.ARFilter(
        class_paths=[unreal.TopLevelAssetPath("/Script/Engine", "SkeletalMesh")],
        recursive_classes=True,
    )
    candidates = list(registry.get_assets(mesh_filter))
    # Prefer meshes that live next to the skeleton
    folder = _folder_of(obj)
    candidates.sort(key=lambda ad: 0 if str(ad.package_path).startswith(folder) else 1)
    for ad in candidates:
        mesh = ad.get_asset()
        if isinstance(mesh, unreal.SkeletalMesh):
            skel = mesh.get_editor_property("skeleton")
            if skel is not None and skel.get_path_name() == skeleton_path:
                return mesh
    raise ToolError("No SkeletalMesh found that uses skeleton %s; pass a SkeletalMesh path instead" % path)


def _ik_rig_for(mesh, folder):
    rig, created = _create_or_load("IK_" + mesh.get_name(), folder,
                                   unreal.IKRigDefinition, unreal.IKRigDefinitionFactory())
    if created:
        ctrl = unreal.IKRigController.get_controller(rig)
        ctrl.set_skeletal_mesh(mesh)
        if hasattr(ctrl, "apply_auto_generated_retarget_definition"):
            ctrl.apply_auto_generated_retarget_definition()
        else:
            raise ToolError("This engine version has no IKRigController.apply_auto_generated_retarget_definition; "
                            "pass an existing 'retargeter' asset instead")
        if hasattr(ctrl, "apply_auto_fbik"):
            ctrl.apply_auto_fbik()
        unreal.EditorAssetLibrary.save_loaded_asset(rig)
    return rig, created


# ---------------------------------------------------------------------------
# retarget_skeleton
# ---------------------------------------------------------------------------

def _set_up_retargeter(rtg, src_rig, tgt_rig, src_mesh, tgt_mesh):
    """Set up a new IK Retargeter: rigs first, then the ops, then the chain mapping."""
    side = unreal.RetargetSourceOrTarget
    rc = unreal.IKRetargeterController.get_controller(rtg)
    rc.set_ik_rig(side.SOURCE, src_rig)
    rc.set_ik_rig(side.TARGET, tgt_rig)
    if hasattr(rc, "add_default_ops"):  # 5.6+ op-stack retargeter
        rc.add_default_ops()
        # set_ik_rig does not hand the target rig to the ops, and an op without it has no chains to map
        if hasattr(rc, "assign_ik_rig_to_all_ops"):
            rc.assign_ik_rig_to_all_ops(side.SOURCE, src_rig)
            rc.assign_ik_rig_to_all_ops(side.TARGET, tgt_rig)
    if hasattr(rc, "set_preview_mesh"):
        rc.set_preview_mesh(side.SOURCE, src_mesh)
        rc.set_preview_mesh(side.TARGET, tgt_mesh)
    rc.auto_map_chains(unreal.AutoMapChainType.FUZZY, True)
    if hasattr(rc, "auto_align_all_bones"):
        rc.auto_align_all_bones(side.TARGET)
    unreal.EditorAssetLibrary.save_loaded_asset(rtg)


def _count_mapped_chains(rtg):
    """(mapped, all) chains of the target rig."""
    rc = unreal.IKRetargeterController.get_controller(rtg)
    rig = rc.get_ik_rig(unreal.RetargetSourceOrTarget.TARGET)
    if rig is None:
        raise ToolError("%s has no target IK Rig. Set it, or delete the asset and call this again" % rtg.get_path_name())
    names = [c.get_editor_property("chain_name") for c in unreal.IKRigController.get_controller(rig).get_retarget_chains()]
    return sum(1 for n in names if str(rc.get_source_chain(n)) not in ("", "None")), len(names)


@tool
def retarget_skeleton(params):
    """Build (or reuse) IK Rigs + an IK Retargeter between two skeletal meshes and
    optionally retarget animation assets with it."""
    source = params.get("source_mesh") or params.get("source")
    target = params.get("target_mesh") or params.get("target")
    if not source or not target:
        raise ToolError("source_mesh and target_mesh are required (SkeletalMesh or Skeleton asset paths)")

    src_mesh = _skeletal_mesh_for(source)
    tgt_mesh = _skeletal_mesh_for(target)
    if src_mesh.get_path_name() == tgt_mesh.get_path_name():
        raise ToolError("source and target resolve to the same SkeletalMesh")

    folder = params.get("output_path") or (_folder_of(tgt_mesh) + "/Retargeting")
    created = []

    retargeter_path = params.get("retargeter")
    if retargeter_path:
        rtg = _load(retargeter_path, unreal.IKRetargeter, "IK Retargeter")
    else:
        src_rig, c1 = _ik_rig_for(src_mesh, folder)
        tgt_rig, c2 = _ik_rig_for(tgt_mesh, folder)
        if c1:
            created.append(src_rig.get_path_name())
        if c2:
            created.append(tgt_rig.get_path_name())

        rtg_name = params.get("retargeter_name") or ("RTG_%s_to_%s" % (src_mesh.get_name(), tgt_mesh.get_name()))
        rtg, c3 = _create_or_load(rtg_name, folder, unreal.IKRetargeter, unreal.IKRetargetFactory())
        if c3:
            created.append(rtg.get_path_name())
            _set_up_retargeter(rtg, src_rig, tgt_rig, src_mesh, tgt_mesh)
        # An existing retargeter is used as it is: its mapping and pose may have been corrected by hand

    mapped, chains = _count_mapped_chains(rtg)
    if not mapped:
        raise ToolError("%s maps none of the %d target chains, so animations would not move the target. "
                        "Open it and map the chains, or delete it and call this again" % (rtg.get_path_name(), chains))

    retargeted = []
    animations = params.get("animations") or []
    if isinstance(animations, str):
        animations = [a.strip() for a in animations.split(",") if a.strip()]
    if animations:
        assets = [_load(p, what="Animation asset") for p in animations]
        suffix = params.get("suffix", "_Retargeted")
        prefix = params.get("prefix", "")
        op = unreal.IKRetargetBatchOperation
        try:
            out = op.duplicate_and_retarget(assets, src_mesh, tgt_mesh, rtg, "", "", prefix, suffix)
        except TypeError:
            out = op.duplicate_and_retarget(assets_to_retarget=assets, source_mesh=src_mesh, target_mesh=tgt_mesh,
                                            ik_retarget_asset=rtg, prefix=prefix, suffix=suffix)
        for item in out or []:
            name = getattr(item, "package_name", None)
            retargeted.append(str(name) if name is not None else str(item))
        if not retargeted:
            raise ToolError("IKRetargetBatchOperation produced no assets (check the retargeter chain mapping)")

    return {
        "source_mesh": src_mesh.get_path_name(),
        "target_mesh": tgt_mesh.get_path_name(),
        "retargeter": rtg.get_path_name(),
        "reused_retargeter": rtg.get_path_name() not in created,
        "mapped_chains": mapped,
        "target_chains": chains,
        "created_assets": created,
        "retargeted_assets": retargeted,
    }
