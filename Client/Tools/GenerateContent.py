"""
OpenUT2k4 content generator (Unreal Editor Python).

Creates the small set of generated assets the game expects (see Source/OpenUT2k4/ArenaAssets.h):

  /Game/Materials/M_ArenaSurface   opaque, default lit, world-aligned grid
  /Game/Materials/M_ArenaGlow      unlit, additive, two-sided, soft fresnel falloff
  /Game/Materials/M_ArenaSprite    unlit, additive, two-sided, textured (flipbook / tiling / panning) for effects
  /Game/Materials/M_ArenaSpriteAlpha  same, translucent
  /Game/Materials/M_ArenaParticle{Add,Alpha,Mod,Darken}  UE2 emitter particles (texture x vertex colour)
  /Game/Materials/M_ArenaSkyFace   unlit face of the 3D sky box cube
  /Game/Materials/UT2004/M_Imported*  masters for UT2004 content built at runtime (Source/OpenUT2k4/ArenaRuntimeContent.h)
  /Game/Audio/S_*                  procedurally synthesised sound effects (original)
  /Game/Maps/MainMenu, /Game/Maps/Arena   blank levels with game mode overrides

Run headless:
  UnrealEditor-Cmd <Project>.uproject -run=pythonscript -script=<this file> \
      -unattended -nop4 -nosplash -nullrhi

The script is idempotent: existing assets are rebuilt/overwritten in place.
All audio is synthesised here with plain Python (math/random/struct/wave).
"""

import math
import os
import random
import shutil
import struct
import tempfile
import wave

import unreal

MATERIAL_DIR = "/Game/Materials"
UT2004_MATERIAL_DIR = MATERIAL_DIR + "/UT2004"
AUDIO_DIR = "/Game/Audio"
MAPS_DIR = "/Game/Maps"

SAMPLE_RATE = 44100

MEL = unreal.MaterialEditingLibrary
EAL = unreal.EditorAssetLibrary

_errors = []


def log(msg):
    unreal.log("[GenerateContent] " + msg)


def warn(msg):
    unreal.log_warning("[GenerateContent] " + msg)


def error(msg):
    _errors.append(msg)
    unreal.log_error("[GenerateContent] " + msg)


# =============================================================================
# Materials
# =============================================================================

def get_or_create_material(name, folder=None):
    """Return an empty material asset at <folder or MATERIAL_DIR>/name (existing graph is cleared)."""
    folder = folder or MATERIAL_DIR
    path = "%s/%s" % (folder, name)
    mat = None
    if EAL.does_asset_exist(path):
        mat = EAL.load_asset(path)
        if not isinstance(mat, unreal.Material):
            warn("%s exists but is not a Material; replacing it" % path)
            EAL.delete_asset(path)
            mat = None
    if mat is None:
        tools = unreal.AssetToolsHelpers.get_asset_tools()
        mat = tools.create_asset(name, folder, unreal.Material, unreal.MaterialFactoryNew())
        if mat is None:
            raise RuntimeError("could not create material " + path)
        log("created " + path)
    else:
        # (one call leaves every other node: the engine removes them from the list it is going through)
        while MEL.get_num_material_expressions(mat) > 0:
            MEL.delete_all_material_expressions(mat)
        log("rebuilding " + path)
    return mat


def expr(mat, cls, x, y, **props):
    e = MEL.create_material_expression(mat, cls, x, y)
    if e is None:
        raise RuntimeError("could not create expression %s" % cls.__name__)
    for k, v in props.items():
        e.set_editor_property(k, v)
    return e


def link(src, dst, dst_input="", src_output=""):
    if not MEL.connect_material_expressions(src, src_output, dst, dst_input):
        raise RuntimeError("failed to connect %s -> %s.%s" % (src.get_name(), dst.get_name(), dst_input))


def to_prop(src, prop, src_output=""):
    if not MEL.connect_material_property(src, src_output, prop):
        raise RuntimeError("failed to connect %s -> %s" % (src.get_name(), prop))


def vec_param(mat, name, default, x, y):
    return expr(mat, unreal.MaterialExpressionVectorParameter, x, y,
                parameter_name=name, default_value=unreal.LinearColor(*default))


def scalar_param(mat, name, default, x, y):
    return expr(mat, unreal.MaterialExpressionScalarParameter, x, y,
                parameter_name=name, default_value=float(default))


def set_usages(mat):
    """Usage flags must be baked in the editor, otherwise cooked builds fall back to the default material."""
    names = [
        "MATUSAGE_SKELETAL_MESH",
        "MATUSAGE_INSTANCED_STATIC_MESHES",
        "MATUSAGE_SPLINE_MESH",
        "MATUSAGE_NIAGARA_SPRITES",
        "MATUSAGE_NIAGARA_MESH_PARTICLES",
        "MATUSAGE_NIAGARA_RIBBONS",
        "MATUSAGE_MORPH_TARGETS",
    ]
    for n in names:
        usage = getattr(unreal.MaterialUsage, n, None)
        if usage is None:
            continue
        try:
            # 5.8: set_material_usage is deprecated in favour of set_base_material_usage.
            if hasattr(MEL, "set_base_material_usage"):
                MEL.set_base_material_usage(mat, usage, True)
            else:
                MEL.set_material_usage(mat, usage)
        except Exception as ex:
            warn("could not set usage %s: %s" % (n, ex))


def finish_material(mat):
    MEL.layout_material_expressions(mat)
    errs = MEL.recompile_material(mat)
    if errs:
        for e in errs:
            error("%s compile error: %s" % (mat.get_name(), e))
    else:
        log("%s compiled OK" % mat.get_name())
    EAL.save_loaded_asset(mat, only_if_is_dirty=False)


# -----------------------------------------------------------------------------
# UE2 light and blending. UE2 does all pixel arithmetic on 8 bit gamma values: a lit surface is
# texture * 2 * light, and translucent surfaces blend with the gamma values already in the frame buffer. On a level
# shown with its baked light (MPC_UE2 "Baked" = 1) the masters do the same: they convert to gamma, calculate, and
# convert back to the linear values UE5 works with. "Baked" = 0 leaves every master as a plain UE5 material.
# -----------------------------------------------------------------------------

UE2_COLLECTION = "MPC_UE2"
UE2_KIND_BASE = 76  # the lowest specular byte (0.3) that is a kind of surface, see build_ut2004_master

# G: linear -> gamma, L: gamma -> linear (sRGB curve, continued above 1)
UE2_GAMMA = """struct FUE2
{
	float3 G(float3 c) { c = max(c, 0.0); return lerp(c * 12.92, 1.055 * pow(max(c, 1e-5), 1.0 / 2.4) - 0.055, step(0.0031308, c)); }
	float3 L(float3 g) { g = max(g, 0.0); return lerp(g / 12.92, pow((max(g, 1e-5) + 0.055) / 1.055, 2.4), step(0.04045, g)); }
	// a texture's gamma values; Bit: its bit in "SRGB", see UE2_SRGB
	float3 T(float3 c, float Flags, uint Bit) { return (uint(Flags + 0.5) & Bit) != 0u ? G(c) : c; }
};
FUE2 U;
"""


# On levels with baked light ("Baked" 1) the whole scene holds UE2's own gamma values: every material writes them as they are,
# what blends does so directly in the scene colour (before depth of field, not in the buffers for later passes), like UE2 did
# in its picture. M_ArenaUE2Picture makes linear values of it at the end. Without baked light all is linear.
#
# UE2's picture ends at 1 after each thing that is drawn: ten flames over each other are as bright as one that is white, and the
# smoke before them darkens that. So the scene of such a level has a format that ends at 1, too (UArenaBakedLightSubsystem).

# True where UE2 cuts away what is too near: its near plane is 5 units away (measured), ours nearer, for the weapon in the hand. Solid
# surfaces don't look at it: nobody comes that near to them, but players walk through grass. (An orthographic view has w = 1.)
# (The flag: what the node IsFirstPerson asks for, which the code of UE5's custom outputs can't use.)
UE2_TOO_NEAR = """(Parameters.ScreenPosition.w > 1.5 && Parameters.ScreenPosition.w < 10.0
	&& (GetPrimitiveData(Parameters).Flags & PRIMITIVE_SCENE_DATA_FLAG_IS_FIRST_PERSON) == 0u)"""


def before_dof(mat):
    mat.set_editor_property("translucency_pass", unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)


def build_ue2_picture_material():
    """Turns the scene of a level with baked light, which holds UE2's gamma values, into linear colours."""
    mat = get_or_create_material("M_ArenaUE2Picture", UT2004_MATERIAL_DIR)
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_POST_PROCESS)
    mat.set_editor_property("blendable_location", unreal.BlendableLocation.BL_SCENE_COLOR_BEFORE_DOF)
    out = custom(mat, "UE2 picture", UE2_GAMMA + "return U.L(saturate(Scene.rgb));", 3,
                 [("Scene", scene_texture(mat, unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0, -700, 0), "")], -300, 0)
    to_prop(out, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish_material(mat)


def build_ue2_collection():
    """MPC_UE2, set by Source/OpenUT2k4/ArenaBakedLight.*: Baked (0 / 1), the UE2 light at the camera, used by primitives
    without light of their own, and UE2's distance fog of the camera's zone and of the sky box: colour (gamma values, a: 1
    on) and range (start in centimetres of view depth, 1 / length). SkyTurn: how the view into the sky zone is turned against
    that into the level (quaternion). SolidOrder: the number of solid things without one of their own (ue2_covered)."""
    path = "%s/%s" % (UT2004_MATERIAL_DIR, UE2_COLLECTION)
    if not EAL.does_directory_exist(UT2004_MATERIAL_DIR):
        EAL.make_directory(UT2004_MATERIAL_DIR)
    scalars = [("Baked", 0.0), ("SolidOrder", 65.0)]
    vectors = [("ViewAmbient", (0.5, 0.5, 0.5, 0.0)), ("ViewLightDir", (0.0, 0.0, 1.0, 0.0)), ("ViewLightColor", (0.0, 0.0, 0.0, 0.0)),
               ("FogColor", (0.5, 0.5, 0.5, 0.0)), ("FogRange", (0.0, 0.0, 0.0, 0.0)),
               ("SkyFogColor", (0.5, 0.5, 0.5, 0.0)), ("SkyFogRange", (0.0, 0.0, 0.0, 0.0)),
               ("SkyTurn", (0.0, 0.0, 0.0, 1.0))]
    mpc = EAL.load_asset(path) if EAL.does_asset_exist(path) else None
    if mpc is not None:
        have = [str(x.get_editor_property("parameter_name")) for x in list(mpc.get_editor_property("scalar_parameters"))
                + list(mpc.get_editor_property("vector_parameters"))]
        if have == [n for n, _ in scalars + vectors]:
            return mpc  # materials refer to parameters by guid: keep them
    else:
        mpc = unreal.AssetToolsHelpers.get_asset_tools().create_asset(
            UE2_COLLECTION, UT2004_MATERIAL_DIR, unreal.MaterialParameterCollection, unreal.MaterialParameterCollectionFactoryNew())
        if mpc is None:
            raise RuntimeError("could not create " + path)
    sp, vp = [], []
    for n, v in scalars:
        x = unreal.CollectionScalarParameter()
        x.set_editor_property("parameter_name", n)
        x.set_editor_property("default_value", v)
        sp.append(x)
    for n, v in vectors:
        x = unreal.CollectionVectorParameter()
        x.set_editor_property("parameter_name", n)
        x.set_editor_property("default_value", unreal.LinearColor(*v))
        vp.append(x)
    mpc.set_editor_property("scalar_parameters", sp)
    mpc.set_editor_property("vector_parameters", vp)
    EAL.save_loaded_asset(mpc, only_if_is_dirty=False)
    log("created " + path)
    return mpc


# UE2 filters the bytes of its textures as they are. The runtime content provider (ArenaRuntimeContent::SetMaterialTexture)
# gives these materials textures without sRGB decoding and clears their bit in the scalar "SRGB"; every bit is set by default,
# for textures that are sRGB assets.
UE2_SRGB = {"Base": 1, "Base2": 2, "Layer1": 4, "Layer2": 8, "Layer3": 16, "Layer4": 32, "Cube": 64, "Detail": 128}


def ue2_srgb(mat, x, y):
    return ("SRGB", scalar_param(mat, "SRGB", 255.0, x, y), "")


def ue2_global(mat, name, x, y):
    e = expr(mat, unreal.MaterialExpressionCollectionParameter, x, y)
    e.set_editor_property("collection", build_ue2_collection())
    e.set_editor_property("parameter_name", name)
    return e


def custom(mat, name, code, outputs, inputs, x, y):
    """Custom HLSL node. outputs: 1 to 4 components; inputs: list of (name, expression, output name)."""
    e = expr(mat, unreal.MaterialExpressionCustom, x, y, description=name, code=code,
             output_type={1: unreal.CustomMaterialOutputType.CMOT_FLOAT1, 2: unreal.CustomMaterialOutputType.CMOT_FLOAT2, 3: unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                          4: unreal.CustomMaterialOutputType.CMOT_FLOAT4}[outputs])
    pins = []
    for n, _src, _out in inputs:
        pin = unreal.CustomInput()
        pin.set_editor_property("input_name", n)
        pins.append(pin)
    e.set_editor_property("inputs", pins)
    for n, src, out in inputs:
        link(src, e, n, out)
    return e


def mask(mat, src, channels, x, y):
    m = expr(mat, unreal.MaterialExpressionComponentMask, x, y, r="r" in channels, g="g" in channels, b="b" in channels, a="a" in channels)
    link(src, m)
    return m


def texture_param(mat, name, x, y, uv=None, mip=None):
    t = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, x, y, parameter_name=name)
    white = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
    if white is not None:
        t.set_editor_property("texture", white)
    if uv is not None:
        link(uv, t, "UVs")
    if mip is not None:
        t.set_editor_property("mip_value_mode", unreal.TextureMipValueMode.TMVM_MIP_LEVEL)
        link(mip, t, "Level")
    return t


def texture_object(mat, name, x, y):
    """A texture for a custom node to sample."""
    t = expr(mat, unreal.MaterialExpressionTextureObjectParameter, x, y, parameter_name=name)
    white = unreal.load_asset("/Engine/EngineResources/WhiteSquareTexture")
    if white is not None:
        t.set_editor_property("texture", white)
    return t


def primitive_vector(mat, name, index, x, y):
    """Four floats of the component's custom primitive data."""
    return expr(mat, unreal.MaterialExpressionVectorParameter, x, y, parameter_name=name, default_value=unreal.LinearColor(0, 0, 0, 0),
                use_custom_primitive_data=True, primitive_data_index=index)


def ue2_data(mat, index, x, y):
    """Floats 4 * index ... + 3 of the UE2 custom primitive data (ArenaBakedLight.h describes them)."""
    return primitive_vector(mat, "UE2Data%d" % index, index * 4, x, y)


def ue2_kind(pin):
    """The kind of surface (EArenaSurfaceKind) in floats 4 to 7, a pin of a custom node."""
    return "(uint(%s.w + 0.01) & 15u)" % pin


def ue2_store_kind(kind):
    """The specular value of a kind of surface. UE5 stores it with a noise of half a byte: each kind takes two."""
    return "((%d.5 + 2.0 * (%s)) / 255.0)" % (UE2_KIND_BASE, kind)


def ue2_stored_kind(specular):
    """The kind of surface from the stored specular value (0 to 15, else it is none)."""
    return "floor((round(%s * 255.0) - %d.0) * 0.5)" % (specular, UE2_KIND_BASE)


def ue2_order(pin):
    """The number in the order UT2004 draws things in (UArenaDrawOrder), in floats 4 to 7 as well: 1 to 63 in the sky, from 64
    in the level, 0 none."""
    return "(uint(%s.w + 0.01) >> 4u)" % pin


def ue2_normal(mat, x, y):
    """The vertex normal in world space, right on a stretched mesh as well (DrawScale3D; more than a third of all in the
    maps): the engine's own is only turned with the mesh, UE2 also divides it by the scale before it lights or reflects."""
    return custom(mat, "UE2 normal", """const float3 X = TransformLocalVectorToWorld(Parameters, float3(1.0, 0.0, 0.0));
const float3 Y = TransformLocalVectorToWorld(Parameters, float3(0.0, 1.0, 0.0));
const float3 Z = TransformLocalVectorToWorld(Parameters, float3(0.0, 0.0, 1.0));
const float3 Size = max(float3(length(X), length(Y), length(Z)), 1e-6);
return normalize(X * (dot(N, X) / (Size.x * Size.x * Size.x)) + Y * (dot(N, Y) / (Size.y * Size.y * Size.y)) + Z * (dot(N, Z) / (Size.z * Size.z * Size.z)));""", 3,
                  [("N", expr(mat, unreal.MaterialExpressionVertexNormalWS, x - 200, y), "")], x, y)


def ue2_light(mat, x, y):
    """The light UE2 multiplies the texture with (rgb, 1 = the texture itself) and whether it applies (a).

    Custom primitive data 0 selects its source, 1-3 is ambient light (zone, AmbientGlow):
      0: nothing set, the light at the camera; 1: baked, 2 * lightmap (texture "LightMap", UV 1) * vertex colour + ambient,
      + the lights of 3 that move or appear in the game; 2: full brightness (unlit surfaces); 3: ambient + lights, their
      number in data 4 (-1: there is a lightmap), 5 the colour scale, 8-15 their directions (towards the light, octahedral, 12
      bits each), 16-23 their colours (3 * 8 bits) and 24-31 their distances (12 bits: 8 cm * 2^(n * 14 / 4094), 4095 = the
      sun; 12 bits: share of the light that is the same at any distance, 4095 = strength 1 / distance^2), all as seen from the
      middle of the component. Data 6 is the number of spotlights, which come first (up to 4), + 8 * a bit for each light that
      darkens; 32-35 are the directions (2 * 9 bits) and cones (6 bits) of the spotlights. What belongs to the sky zone is
      drawn turned back by "SkyTurn" and 65536 times as large (AArenaSkybox).
    Terrain has a falloff of its own, 1 / (2.5 + 20 * (distance / radius)^2): there the second 12 bits of a distance are the
    light's radius, and data 6 has another bit for each light (2048 * ...) without the 2.5 (LE_QuadraticNonIncidence).
    Lights are calculated per vertex, and limited to 2 there, like UE2 did; those of an xEmitter's mesh particles to 1 (data 6:
    + 524288)."""
    data = [ue2_data(mat, i, x - 1300, y + 130 * i) for i in range(9)]
    normal = ue2_normal(mat, x - 1300, y + 1050)
    relative = unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS
    place = expr(mat, unreal.MaterialExpressionSubtract, x - 1100, y + 1400)
    link(expr(mat, unreal.MaterialExpressionWorldPosition, x - 1300, y + 1400, world_position_shader_offset=relative), place, "A")
    link(expr(mat, unreal.MaterialExpressionObjectPositionWS, x - 1300, y + 1500, origin_type=unreal.PositionOrigin.CAMERA_RELATIVE), place, "B")
    vertex = custom(mat, "UE2 lights", """struct FUnpack
{
	float3 Direction(float2 o)
	{
		float3 v = float3(o, 1.0 - abs(o.x) - abs(o.y));
		if (v.z < 0.0)
			v.xy = float2((1.0 - abs(o.y)) * (o.x >= 0.0 ? 1.0 : -1.0), (1.0 - abs(o.x)) * (o.y >= 0.0 ? 1.0 : -1.0));
		return normalize(v);
	}
} U;
const bool Stored = P0.x > 0.5 && P0.x < 1.5;
const float3 Baked = 2.0 * VC.rgb + P0.yzw;
float3 light = 0.0;
float3 n = normalize(N);
if (P0.x > 2.5 || (Stored && P1.x > 0.5))
{
	light = Stored ? Baked : P0.yzw;
	const uint Kind = """ + ue2_kind("P1") + """;
	const bool Ground = Stored && Kind == 3u;
	if (Kind == 5u)
	{
		n += 2.0 * cross(Turn.xyz, cross(Turn.xyz, n) + Turn.w * n);
		Place = (Place + 2.0 * cross(Turn.xyz, cross(Turn.xyz, Place) + Turn.w * Place)) / 65536.0;
	}
	float D[8] = { D0.x, D0.y, D0.z, D0.w, D1.x, D1.y, D1.z, D1.w };
	float C[8] = { C0.x, C0.y, C0.z, C0.w, C1.x, C1.y, C1.z, C1.w };
	float E[8] = { E0.x, E0.y, E0.z, E0.w, E1.x, E1.y, E1.z, E1.w };
	float S[4] = { S0.x, S0.y, S0.z, S0.w };
	int Num = min(int(P1.x + 0.5), 8);
	uint kinds = uint(P1.z);
	for (int i = 0; i < Num; ++i)
	{
		// (whole numbers of 24 bits: adding 0.5 would round the big ones up)
		uint d = uint(D[i]), c = uint(C[i]), e = uint(E[i]);
		// the light from this vertex, in units of its distance from the middle
		uint code = e & 4095u, same = e >> 12u;
		float3 v = U.Direction(float2(d & 4095u, d >> 12u) / 2047.0 - 1.0) - Place * (code == 4095u ? 0.0 : exp2(-14.0 / 4094.0 * code) / 8.0);
		float r = max(length(v), 0.02);
		float strength = same == 4095u ? 1.0 / (r * r) : 1.0 / lerp(r, 1.0, same / 4094.0);
		if (Ground)
		{
			float x = r * exp2(14.0 / 4094.0 * (float(code) - float(same)));
			strength = 1.0 / (((kinds >> (11u + i)) & 1u ? 0.0 : 2.5) + 20.0 * x * x);
		}
		if (i < int(kinds & 7u) && i < 4)
		{
			uint s = uint(S[i]);
			float beam = -dot(v, U.Direction(float2(s & 511u, (s >> 9u) & 511u) / 255.0 - 1.0)) / r;
			strength *= beam > cos(1.5707963 / 64.0 * (s >> 18u)) ? beam * beam : 0.0;
		}
		if ((kinds >> (3u + i)) & 1u)
			strength = -strength;
		light += float3(c & 255u, (c >> 8u) & 255u, c >> 16u) * (P1.y / 255.0 * strength) * saturate(dot(n, v) / r);
	}
}
else if (Stored)
	light = Baked;
else if (P0.x > 1.5)
	light = 1.0;
else
	light = ViewAmbient.rgb + ViewColor.rgb * saturate(dot(n, ViewDir.xyz));
light = clamp(light, 0.0, P0.x > 2.5 && ((uint(P1.z) >> 19u) & 1u) != 0u ? 1.0 : 2.0);
// (what the pixel shader adds to the baked light)
return !Stored ? light : P1.x < -0.5 ? 0.0 : light - Baked;""", 3, [("P0", data[0], "RGBA"), ("P1", data[1], "RGBA"), ("D0", data[2], "RGBA"), ("D1", data[3], "RGBA"),
                      ("C0", data[4], "RGBA"), ("C1", data[5], "RGBA"), ("E0", data[6], "RGBA"), ("E1", data[7], "RGBA"),
                      ("S0", data[8], "RGBA"), ("VC", expr(mat, unreal.MaterialExpressionVertexColor, x - 1300, y + 1600), ""),
                      ("N", normal, ""), ("Place", place, ""), ("Turn", ue2_global(mat, "SkyTurn", x - 1300, y + 1300), ""),
                      ("ViewAmbient", ue2_global(mat, "ViewAmbient", x - 1300, y + 1000), ""),
                      ("ViewColor", ue2_global(mat, "ViewLightColor", x - 1300, y + 1100), ""),
                      ("ViewDir", ue2_global(mat, "ViewLightDir", x - 1300, y + 1200), "")], x - 900, y)
    interpolated = expr(mat, unreal.MaterialExpressionVertexInterpolator, x - 600, y)
    link(vertex, interpolated)
    uv1 = expr(mat, unreal.MaterialExpressionTextureCoordinate, x - 900, y + 400, coordinate_index=1)
    lightmap = texture_param(mat, "LightMap", x - 700, y + 400, uv1)
    vc = expr(mat, unreal.MaterialExpressionVertexColor, x - 700, y + 650)
    code = """float3 light = Lights + (P.x > 0.5 && P.x < 1.5 ? 2.0 * LM * VC + P.yzw : 0.0);
return float4(clamp(light, 0.0, 2.0), Baked);"""
    return custom(mat, "UE2 light", code, 4, [("P", data[0], "RGBA"), ("Lights", interpolated, ""), ("LM", lightmap, "RGB"), ("VC", vc, ""),
                                              ("Baked", ue2_global(mat, "Baked", x - 700, y + 800), "")], x, y)


def ue2_vertex_alpha(mat, x, y):
    """Alpha of the light: meshes with baked light have one in their vertex colours, which UE2 multiplies with the alpha of
    the texture it lights (ArenaMaterialProgram.cpp). 1 for all others."""
    return custom(mat, "UE2 vertex alpha", "return P.x > 0.5 && P.x < 1.5 ? VC : 1.0;", 1,
                  [("P", ue2_data(mat, 0, x - 300, y), "RGBA"), ("VC", expr(mat, unreal.MaterialExpressionVertexColor, x - 300, y + 100), "A")], x, y)


def ue2_fog(mat, x, y, scene=False):
    """UE2 distance fog: its colour (gamma values, rgb) and amount (a, linear in the view depth) at the pixel, or at the
    scene behind it (scene). UE2 fogs opaque and alpha blended surfaces to the fog's colour, modulating ones to middle
    grey and all that add or darken to black."""
    depth = expr(mat, unreal.MaterialExpressionSceneDepth if scene else unreal.MaterialExpressionPixelDepth, x - 300, y)
    # (sprites have no custom primitive data, their material tells)
    particle = [("InSky", scalar_param(mat, "Sky", 0.0, x - 300, y + 600), "")] if mat.get_name().startswith("M_ArenaParticle") else []
    return custom(mat, "UE2 fog", """bool Sky = """ + ("InSky > 0.5 || " if particle else "") + ue2_kind("P") + """ == 5u;
float4 Range = Sky ? SkyRange : MainRange;
float4 Color = Sky ? SkyColor : MainColor;
return float4(Color.rgb, Color.a * saturate((Depth - Range.x) * Range.y));""", 4,
                  [("Depth", depth, ""), ("P", ue2_data(mat, 1, x - 300, y + 100), "RGBA"),
                   ("MainColor", ue2_global(mat, "FogColor", x - 300, y + 200), ""), ("MainRange", ue2_global(mat, "FogRange", x - 300, y + 300), ""),
                   ("SkyColor", ue2_global(mat, "SkyFogColor", x - 300, y + 400), ""),
                   ("SkyRange", ue2_global(mat, "SkyFogRange", x - 300, y + 500), "")] + particle, x, y)


# The decorations of a terrain (grass, bushes, stones; ArenaDecorations.cpp) and the order in which UT2004 draws them. Pins:
# "Grown", "Own", "Blade" are what their vertices tell (ue2_decoration; the place of the piece on the terrain, texture coordinate 2;
# the number of the blade among those of all layers of all terrains, vertex alpha), "R", "Grid" and "B" floats 8 to 19 of the custom
# primitive data (FArenaDecorationsProxy::Describe), which each layer has for itself in each sector:
#   R: distances where the layer begins to fade and where it is gone; how its pieces are ordered (0 as listed: quad by quad, 1 far
#      ones first, 2 near ones first) + 4 * its first blade + 1024 * the number of its blades; 1 / how much larger it is drawn (in
#      the sky)
#   Grid: the terrain's first corner and the size of its sectors
#   B: how many bits of the order are for the blade + 8 * the first blade on this terrain + 1024 * the number of those; quads along a
#      sector; order 0: how many quads away from a fragment its piece can stand, else the distance one step of "Piece" is; what the
#      table is about: its first column + 128 * its first row + 16384 * the number of its columns
# "Before0" to "Before3" (floats 20 to 35) are that table: a bit for each sector, row by row, 24 in each number: 1 if it was drawn
# before this one. (UE2 sorts them by the middles of their boxes. One with a cliff can come before others that are farther away.)
UE2_GROWN = """const uint Mode = uint(R.z + 0.5) & 3u, First = uint(R.z + 0.5) >> 2 & 255u, Num = uint(R.z + 0.5) >> 10;
const uint BladeBits = uint(B.x + 0.5) & 7u, PieceMask = (1024u >> BladeBits) - 1u, OwnBlade = uint(Blade * 255.0 + 0.5);
const float Middle = float((PieceMask + 1u) >> 1), Span = 2.0 * B.z + 1.0;
const float3 Here = Pix * R.w, Place = Grown.xyz * R.w; // (from the camera: this fragment, and its piece)
const float2 Quad = Grid.zw / B.y, OwnQuad = floor((Own - Grid.xy) / Quad), Sector = floor(OwnQuad / B.y);
const uint Parity = uint(abs(Sector.x + Sector.y) + 0.5) & 1u;
const uint OwnDepth = (asuint(Parameters.SvPosition.z) >> 15) - 1u;
"""


def ue2_decoration(mat, x, y):
    """The place of a decoration's piece from the camera (xyz) and the light of the suns on it (w), from texture coordinates 2 and 3
    of its vertices: float4."""
    at, rest = (expr(mat, unreal.MaterialExpressionTextureCoordinate, x - 1100, y + 100 * i, coordinate_index=2 + i) for i in range(2))
    place = expr(mat, unreal.MaterialExpressionTransformPosition, x - 700, y,
                 transform_source_type=unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL,
                 transform_type=unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_TRANSLATED_WORLD)
    link(custom(mat, "UE2 place", "return float3(At, Rest.x);", 3, [("At", at, ""), ("Rest", rest, "")], x - 900, y), place)
    vertex = custom(mat, "UE2 decoration", "return float4(Place, Rest.y);", 4, [("Rest", rest, ""), ("Place", place, "")], x - 400, y)
    interpolated = expr(mat, unreal.MaterialExpressionVertexInterpolator, x, y)
    link(vertex, interpolated)
    return interpolated


def ue2_grown_pins(mat, grown, x, y):
    """The pins of UE2_GROWN."""
    return [("Grown", grown, ""), ("Own", expr(mat, unreal.MaterialExpressionTextureCoordinate, x, y, coordinate_index=2), ""),
            ("Blade", expr(mat, unreal.MaterialExpressionVertexColor, x, y + 100), "A"),
            ("Pix", expr(mat, unreal.MaterialExpressionWorldPosition, x, y + 200,
                         world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS), "")] + [
        (name, ue2_data(mat, 2 + i, x, y + 300 + 100 * i), "RGBA") for i, name in enumerate(("R", "Grid", "B"))]


def build_decoration_cover(name, layered):
    """What the decorations of terrains cover: the pass that draws the custom depth uses this material for them. UT2004 draws them
    one after the other, and what one of them has written its depth for hides what comes later behind it, however transparent it is
    there; what came earlier shows through. So the depth tells when it was written: below its highest 8 bits (of the mantissa)
    are 11 for the order, the last 4 are lost in the calculation. The order: 1 bit that differs between neighbouring sectors, the
    piece (how much farther away it is than the fragment, or how many quads beside it), the blade. See ue2_covered."""
    mat = get_or_create_material(name, UT2004_MATERIAL_DIR)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("opacity_mask_clip_value", 0.5)
    # (the other mode multiplies the offset by the cosine between the ray and the view)
    mat.set_editor_property("pixel_depth_offset_mode", unreal.PixelDepthOffsetMode.PDOM_LEGACY)
    # (Python can't reach the pin "Pixel Depth Offset" of the material itself)
    mat.set_editor_property("use_material_attributes", True)
    out = expr(mat, unreal.MaterialExpressionMakeMaterialAttributes, 0, 400)
    set_usages(mat)
    tex, grown, _, program = ue2_decoration_program(mat, layered)
    pins = ue2_grown_pins(mat, grown, -900, 1300)
    link(custom(mat, "UE2 alpha test", """const float Fade = saturate((R.y - length(Grown.xyz) * R.w) / max(R.y - R.x, 0.01));
return Parameters.ScreenPosition.w * R.w > 10.0 && (MaskRef <= 0.0 || lerp(T.a, P.a, Baked) * Fade >= MaskRef) ? 1.0 : 0.0;""", 1,
                [("T", tex, ""), ("P", program, ""), ("Baked", ue2_global(mat, "Baked", -700, 1000), ""), ("Grown", grown, ""), pins[4],
                 ("MaskRef", scalar_param(mat, "MaskRef", 0.0, -700, 600), "")], -300, 300), out, "OpacityMask")
    link(custom(mat, "UE2 depth and order", UE2_GROWN + """const float Farther = Parameters.SvPosition.z / asfloat(OwnDepth << 15 | 0x4000u);
const float2 Beside = clamp(OwnQuad - floor((Own + Here.xy * Farther - Place.xy - Grid.xy) / Quad) + B.z, 0.0, 2.0 * B.z);
const float Piece = Mode == 0u ? Beside.y * Span + Beside.x : floor((length(Place) - length(Here) * Farther) / B.z + 0.5) + Middle;
const uint Order = Parity << 10 | uint(clamp(Piece, 0.0, float(PieceMask))) << BladeBits | OwnBlade;
return Parameters.ScreenPosition.z / asfloat(OwnDepth << 15 | Order << 4 | 8u) - Parameters.ScreenPosition.w;""", 1, pins, -300, 500), out, "PixelDepthOffset")
    to_prop(out, unreal.MaterialProperty.MP_MATERIAL_ATTRIBUTES)
    finish_material(mat)


def ue2_covered(mat, x, y, particles=False, grown=None):
    """1 where UE2 does not draw a see-through surface, because something that was drawn before is in front of it, or something
    that was drawn after it has covered it again.

    Most see-through surfaces write their depth. The custom depth has the nearest of them, the custom stencil its number. What
    is clearly see-through is only in every second pixel (build_ut2004_master), the others have what lies behind it: two pixels
    are looked at. What is solid tells in the G-buffer whether it is BSP (specular) and else its number (metallic): it covers
    those with lower numbers in front of it, unless they wrote their depth. Particles come last, but for those on a bone, which
    have the number of what carries them. Solid mesh particles have the numbers from 240, the others 256 + how many of these
    were drawn before them. The decorations of terrains have the last number of the level and of the sky (239, 63) and are in every
    pixel where they cover something. grown: this is one of them (ue2_grown_pins), the depth tells which others came before it
    (build_decoration_cover). What is too near is not drawn either (UE2_TOO_NEAR)."""
    pair = custom(mat, "UE2 other pixel", """const float2 At = GetViewportUV(Parameters);
return At + float2((uint(Parameters.SvPosition.x) & 1u) != 0u ? -1.0 : 1.0, 0.0) * View.ViewSizeAndInvSize.zw;""", 2, [], x - 600, y)
    depth, stencil, depth2, stencil2 = (scene_texture(mat, which, x - 300, y + 100 * i) for i, which in enumerate(
        (unreal.SceneTextureId.PPI_CUSTOM_DEPTH, unreal.SceneTextureId.PPI_CUSTOM_STENCIL) * 2))
    for other in (depth2, stencil2):
        link(pair, other)
    pins = [("NearestA", depth, ""), ("StencilA", stencil, ""), ("NearestB", depth2, ""), ("StencilB", stencil2, ""),
            ("Depth", expr(mat, unreal.MaterialExpressionPixelDepth, x - 300, y + 400), ""), ("Baked", ue2_global(mat, "Baked", x - 300, y + 500), "")]
    if particles:
        code = "uint Own = 256u;\n"
        if mat.get_name().startswith("M_ArenaParticle"):
            pins += [("InSky", scalar_param(mat, "Sky", 0.0, x - 300, y + 600), ""), ("P", ue2_data(mat, 1, x - 300, y + 700), "RGBA")]
            code = "uint Own = %s;\nif (Own == 0u) Own = InSky > 0.5 ? 64u : 256u;\n" % ue2_order("P")
    else:
        pins += [("P", ue2_data(mat, 1, x - 300, y + 600), "RGBA"), ("Kind", scene_texture(mat, unreal.SceneTextureId.PPI_STORED_SPECULAR, x - 300, y + 700), ""),
                 ("Number", scene_texture(mat, unreal.SceneTextureId.PPI_METALLIC, x - 300, y + 800), ""),
                 ("SolidOrder", ue2_global(mat, "SolidOrder", x - 300, y + 900), ""), ("WritesDepth", scalar_param(mat, "WritesDepth", 0.0, x - 300, y + 1000), "")]
        code = """uint Own = %s;
if (Own == 0u) Own = %s == 5u ? 64u : 256u;
""" % (ue2_order("P"), ue2_kind("P"))
    if grown:
        # ("Own" is another pin there; the last four: which sectors were drawn before this one)
        pins += grown + [("Before%d" % i, ue2_data(mat, 5 + i, x - 300, y + 1700 + 100 * i), "RGBA") for i in range(4)]
        code = code.replace("Own", "Number0") + """#if !SCENE_TEXTURES_DISABLED
const uint Stored = asuint(SceneTexturesStruct.CustomDepthTexture.Load(int3(Parameters.SvPosition.xy, 0)).r), Nearest = uint(StencilA.r + 0.5);
""" + UE2_GROWN + """if ((Nearest == 239u || Nearest == 63u) && Stored >> 15 > OwnDepth)
{
	// (another decoration is nearer: was it there before?)
	const uint Order = Stored >> 4 & 2047u, Blade0 = Order & ((1u << BladeBits) - 1u);
	const float Piece0 = float(Order >> BladeBits & PieceMask), Farther = Parameters.SvPosition.z / asfloat((Stored >> 15) << 15 | 0x4000u);
	const float2 There = (Own + Here.xy * Farther - Place.xy - Grid.xy) / Grid.zw, In = frac(There); // (on the terrain, in sectors)
	float2 Sector0 = floor(There);
	if ((uint(abs(Sector0.x + Sector0.y) + 0.5) & 1u) != Order >> 10)
	{
		// (it leans across the border of its own)
		const float2 Border = (0.5 - abs(In - 0.5)) * abs(Grid.zw);
		Sector0 += Border.x < Border.y ? float2(In.x < 0.5 ? -1.0 : 1.0, 0.0) : float2(0.0, In.y < 0.5 ? -1.0 : 1.0);
	}
	const uint Ground = uint(B.x + 0.5) >> 3 & 127u, Table = uint(B.w + 0.5), Columns = Table >> 14;
	// (nobody knows which triangle of the same blade came first: what is nearer covers it, but not itself)
	const bool Later = Blade0 < OwnBlade || Blade0 == OwnBlade && Stored >> 15 > OwnDepth + 1u;
	bool Hidden;
	if (Blade0 < Ground || Blade0 >= Ground + (uint(B.x + 0.5) >> 10)) Hidden = Blade0 < Ground; // (on another terrain)
	else if (any(Sector0 != Sector))
	{
		const float2 Cell = Sector0 - float2(Table & 127u, Table >> 7 & 127u);
		const uint Bit = uint(max(Cell.y * float(Columns) + Cell.x, 0.0) + 0.5);
		Hidden = all(Cell >= 0.0) && Cell.x < float(Columns) && Bit < 384u
			&& (uint(float4x4(Before0, Before1, Before2, Before3)[Bit / 96u][Bit / 24u & 3u]) >> Bit % 24u & 1u) != 0u;
	}
	else if (Blade0 < First || Blade0 >= First + Num) Hidden = Blade0 < First; // (another layer)
	else if (Mode == 0u)
	{
		const float2 Quads = floor((Own + Here.xy * Farther - Place.xy - Grid.xy) / Quad) + float2(fmod(Piece0, Span), floor(Piece0 / Span)) - B.z - OwnQuad;
		Hidden = Quads.y != 0.0 ? Quads.y < 0.0 : Quads.x != 0.0 ? Quads.x < 0.0 : Later;
	}
	else
	{
		const float Behind = length(Here) * Farther + (Piece0 - Middle) * B.z - length(Place);
		Hidden = abs(Behind) < 0.75 * B.z ? Later : (Behind > 0.0) == (Mode == 1u);
	}
	if (Hidden) return 1.0;
}
#endif
"""
    code = ("if (%s) return 1.0;\n" % ("Parameters.ScreenPosition.w * R.w < 10.0" if grown else UE2_TOO_NEAR)) + code
    code += """if (Baked < 0.5) return 0.0;
for (uint i = 0u; i < 2u; ++i)
{
	const uint Before = uint((i == 0u ? StencilA.r : StencilB.r) + 0.5);
	const bool Grown = Before == 239u || Before == 63u;
	if (Before > 0u && (Grown ? Before <= Own && i == 0u : Before < Own) && (i == 0u ? NearestA.r : NearestB.r) < Depth * 0.99999 - 0.1) return 1.0;
}
""" if not grown else """if (Baked < 0.5) return 0.0;
for (uint i = 0u; i < 2u; ++i)
{
	const uint Before = uint((i == 0u ? StencilA.r : StencilB.r) + 0.5);
	if (Before > 0u && Before < Number0 && Before != 63u && (i == 0u ? NearestA.r : NearestB.r) < Depth * 0.99999 - 0.1) return 1.0;
}
"""
    if particles and mat.get_name().startswith("M_ArenaParticle"):
        pins.append(("Number", scene_texture(mat, unreal.SceneTextureId.PPI_METALLIC, x - 300, y + 800), ""))
        code += """const uint Splinter = uint(Number.r * 255.0 + 0.5);
if (Splinter >= 240u && Splinter + 16u >= Own) return 1.0;
"""
    if not particles:
        code += """if (WritesDepth < 0.5)
{
	// (the level itself, kinds 1 and 3, comes before all others; 5: the sky)
	const float Code = %s, Surface = Code > 7.5 ? Code - 8.0 : Code;
	const uint Solid = uint(Number.r * 255.0 + 0.5);
	if (Code > -0.5 && Code < 15.5 && Surface != 1.0 && Surface != 3.0 && (Solid > 0u || Surface == 5.0 ? Solid : uint(SolidOrder + 0.5)) > %s) return 1.0;
}
""" % (ue2_stored_kind("Kind.r"), "Number0" if grown else "Own")
    return custom(mat, "UE2 covered", code + "return 0.0;", 1, pins, x, y)


def scene_color(mat, x, y):
    """The scene behind a translucent surface (linear)."""
    return expr(mat, unreal.MaterialExpressionSceneColor, x, y)


def ue2_dual_output(mat, code, pins, opacity=None):
    """An unlit effect that changes each colour of the scene by itself: code defines "Add" and "Mul", and the scene becomes
    Add + Mul * scene. opacity: a node that returns 0.5, for what it cuts out.

    Only UE5's thin translucent shading model can do that (dual source blending). It calculates (diffuse + emissive) * opacity
    and transmittance ^ (1 / N.V) * (1 - opacity): with a black, matt surface that faces the camera and an opacity of a half,
    half of twice the values given here."""
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_THIN_TRANSLUCENT)
    mat.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE_PER_PIXEL_LIGHTING)
    mat.set_editor_property("tangent_space_normal", False)
    before_dof(mat)
    to_prop(custom(mat, "UE2 add", code + "\nreturn 2.0 * Add;", 3, pins, -300, 0), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    to_prop(opacity or expr(mat, unreal.MaterialExpressionConstant, -100, 150, r=0.5), unreal.MaterialProperty.MP_OPACITY)
    for prop, value in ((unreal.MaterialProperty.MP_SPECULAR, 0.0), (unreal.MaterialProperty.MP_METALLIC, 0.0), (unreal.MaterialProperty.MP_ROUGHNESS, 1.0)):
        to_prop(expr(mat, unreal.MaterialExpressionConstant, -100, 150, r=value), prop)
    to_prop(expr(mat, unreal.MaterialExpressionConstant3Vector, -100, 250, constant=unreal.LinearColor(0.0, 0.0, 0.0, 1.0)), unreal.MaterialProperty.MP_BASE_COLOR)
    to_prop(expr(mat, unreal.MaterialExpressionCameraVectorWS, -100, 350), unreal.MaterialProperty.MP_NORMAL)
    keep = custom(mat, "UE2 multiply", code + "\nreturn max(2.0 * Mul, 1e-6);", 3, pins, -300, 500)
    out = expr(mat, unreal.MaterialExpressionThinTranslucentMaterialOutput, 0, 500)
    link(keep, out, "TransmittanceColor")
    link(expr(mat, unreal.MaterialExpressionConstant, -100, 650, r=1.0), out, "SurfaceCoverage")


# (STEREO_MOTION_VECTORS: only the shaders that write velocities know the word; what covers a pixel doesn't matter there)
UE2_CLIP_COVERED = "#ifndef STEREO_MOTION_VECTORS\nclip(0.5 - Covered);\n#endif\n"


def ue2_modulate_output(mat, code, pins, opacity=None):
    """Multiplies the scene with "F", which code defines, up to 2 like FB_Modulate ("Classic": the linear factor without baked
    light). A target that ends at 1 lets no factor above 1 blend into it, so what F has above 1 is added: that share of the solid
    scene, as it is before anything see-through."""
    ue2_dual_output(mat, code + """
float3 Add = max(F - 1.0, 0.0) * Scene * Baked;
float3 Mul = lerp(Classic, min(F, 1.0), Baked);""", pins + [("Scene", scene_color(mat, -700, 750), "")], opacity)


def ue2_additive_output(mat, code, pins, fogged=True):
    """An additive, unlit effect. code defines "Classic" (linear) and "S" (gamma values), which UE2 adds with FB_Translucent:
    S + scene * (1 - S), or if code sets Weight to -1 plainly: S + scene. UE2 does not fog light coronas (fogged=False), and
    nothing covers them."""
    opacity = custom(mat, "UE2 not covered", UE2_CLIP_COVERED + "return 0.5;", 1, [("Covered", ue2_covered(mat, -700, 1700, True), "")], -300, 150) if fogged else None
    ue2_dual_output(mat, UE2_GAMMA + "float Weight = 1.0;\n" + code + ("\nS *= 1.0 - Fog.a;" if fogged else "") + """
float3 Add = lerp(Classic, S, Baked);
float3 Mul = Weight < 0.0 ? 1.0 : 1.0 - S * Baked;""",
                    pins + [("Baked", ue2_global(mat, "Baked", -700, 800), "")]
                    + ([("Fog", ue2_fog(mat, -700, 900), "")] if fogged else []), opacity)


def ue2_translucent_output(mat, code, pins):
    """Colour and opacity (premultiplied) of an alpha blended, unlit effect: code defines "Classic" (linear colour, opacity)
    and "S" (gamma values), and may set Premultiplied to 1 (S + scene * (1 - opacity))."""
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ALPHA_COMPOSITE)
    before_dof(mat)
    out = custom(mat, "UE2 blend", UE2_GAMMA + UE2_CLIP_COVERED + "float Premultiplied = 0.0;\n" + code + """
float a = saturate(Classic.a);
S = Premultiplied > 0.5 ? S * (1.0 - Fog.a) : lerp(S, Fog.rgb, Fog.a) * a;
return float4(lerp(Classic.rgb * a, S, Baked), a);""", 4,
                 pins + [("Baked", ue2_global(mat, "Baked", -700, 800), ""), ("Fog", ue2_fog(mat, -700, 900), ""),
                         ("Covered", ue2_covered(mat, -700, 1700, True), "")], -300, 0)
    to_prop(mask(mat, out, "rgb", -100, 0), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    to_prop(mask(mat, out, "a", -100, 150), unreal.MaterialProperty.MP_OPACITY)


def build_surface_material():
    mat = get_or_create_material("M_ArenaSurface")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    mat.set_editor_property("two_sided", False)
    set_usages(mat)

    color = vec_param(mat, "Color", (0.5, 0.5, 0.5, 1.0), -1400, -400)
    emissive = vec_param(mat, "Emissive", (0.0, 0.0, 0.0, 1.0), -1400, 400)
    roughness = scalar_param(mat, "Roughness", 0.6, -1400, 200)
    metallic = scalar_param(mat, "Metallic", 0.0, -1400, 300)
    grid_scale = scalar_param(mat, "GridScale", 1.0, -2200, 0)

    # p = WorldPosition / (400 * GridScale)   -> one grid cell every 4 m at GridScale 1
    cell = expr(mat, unreal.MaterialExpressionMultiply, -2000, 0, const_b=400.0)
    link(grid_scale, cell, "A")
    world_pos = expr(mat, unreal.MaterialExpressionWorldPosition, -2000, -150)
    p = expr(mat, unreal.MaterialExpressionDivide, -1850, -100)
    link(world_pos, p, "A")
    link(cell, p, "B")

    # d = 0.5 - |frac(p) - 0.5|   distance (in cells) to the nearest cell edge, per axis
    fr = expr(mat, unreal.MaterialExpressionFrac, -1700, -100)
    link(p, fr)
    centred = expr(mat, unreal.MaterialExpressionSubtract, -1600, -100, const_b=0.5)
    link(fr, centred, "A")
    ab = expr(mat, unreal.MaterialExpressionAbs, -1500, -100)
    link(centred, ab)
    dist = expr(mat, unreal.MaterialExpressionSubtract, -1400, -100, const_a=0.5)
    link(ab, dist, "B")

    # line = 1 - saturate(d / width)   thin lines (~5 cm at GridScale 1)
    scaled = expr(mat, unreal.MaterialExpressionDivide, -1300, -100, const_b=0.012)
    link(dist, scaled, "A")
    sat = expr(mat, unreal.MaterialExpressionSaturate, -1200, -100)
    link(scaled, sat)
    lines = expr(mat, unreal.MaterialExpressionOneMinus, -1100, -100)
    link(sat, lines)

    # Ignore the axis along the surface normal (that axis is constant across the face).
    normal = expr(mat, unreal.MaterialExpressionVertexNormalWS, -1300, 50)
    nabs = expr(mat, unreal.MaterialExpressionAbs, -1200, 50)
    link(normal, nabs)
    nweight = expr(mat, unreal.MaterialExpressionOneMinus, -1100, 50)
    link(nabs, nweight)
    weighted = expr(mat, unreal.MaterialExpressionMultiply, -1000, -50)
    link(lines, weighted, "A")
    link(nweight, weighted, "B")

    mr = expr(mat, unreal.MaterialExpressionComponentMask, -900, -150, r=True, g=False, b=False, a=False)
    mg = expr(mat, unreal.MaterialExpressionComponentMask, -900, -50, r=False, g=True, b=False, a=False)
    mb = expr(mat, unreal.MaterialExpressionComponentMask, -900, 50, r=False, g=False, b=True, a=False)
    for m in (mr, mg, mb):
        link(weighted, m)
    max1 = expr(mat, unreal.MaterialExpressionMax, -800, -100)
    link(mr, max1, "A")
    link(mg, max1, "B")
    max2 = expr(mat, unreal.MaterialExpressionMax, -700, -50)
    link(max1, max2, "A")
    link(mb, max2, "B")

    # shade = lerp(1, 0.75, line): lines darken the base colour by 25%
    shade = expr(mat, unreal.MaterialExpressionLinearInterpolate, -600, -50, const_a=1.0, const_b=0.75)
    link(max2, shade, "Alpha")
    base = expr(mat, unreal.MaterialExpressionMultiply, -400, -300)
    link(color, base, "A")
    link(shade, base, "B")

    to_prop(base, unreal.MaterialProperty.MP_BASE_COLOR)
    to_prop(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
    to_prop(metallic, unreal.MaterialProperty.MP_METALLIC)
    glow = custom(mat, "UE2 shade", UE2_GAMMA + """float3 S = lerp(saturate(U.G(Color) * Light.rgb + U.G(Emissive)), Fog.rgb, Fog.a);
return lerp(Emissive, S, Light.a);""", 3,
                  [("Color", base, ""), ("Emissive", emissive, "RGB"), ("Light", ue2_light(mat, -700, 900), ""),
                   ("Fog", ue2_fog(mat, -700, 700), "")], -300, 500)
    to_prop(glow, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish_material(mat)


def build_glow_material():
    mat = get_or_create_material("M_ArenaGlow")
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    # Keep the normal depth test (glow is occluded by walls); additive translucency never writes depth,
    # so overlapping glows do not sort-pop against each other.
    mat.set_editor_property("disable_depth_test", False)
    set_usages(mat)

    color = vec_param(mat, "Color", (1.0, 1.0, 1.0, 1.0), -900, -200)
    intensity = scalar_param(mat, "Intensity", 8.0, -900, 0)
    opacity = scalar_param(mat, "Opacity", 1.0, -900, 100)

    # Soft falloff towards silhouette edges: facing = 1 - fresnel(exp 2.5); glow = lerp(0.08, 1, facing)
    fres = expr(mat, unreal.MaterialExpressionFresnel, -900, 250, exponent=2.5, base_reflect_fraction=0.0)
    facing = expr(mat, unreal.MaterialExpressionOneMinus, -750, 250)
    link(fres, facing)
    falloff = expr(mat, unreal.MaterialExpressionLinearInterpolate, -600, 250, const_a=0.08, const_b=1.0)
    link(facing, falloff, "Alpha")

    ue2_additive_output(mat, """float3 Classic = GlowColor * Intensity * Opacity * Falloff;
float3 S = saturate(U.G(GlowColor)) * saturate(Intensity * Opacity) * Falloff;""",
                        [("GlowColor", color, ""), ("Intensity", intensity, ""), ("Opacity", opacity, ""), ("Falloff", falloff, "")])
    finish_material(mat)


def build_sprite_material(name, translucent):
    """Textured effect material for runtime-built sprites, beams and rings (Source/OpenUT2k4/ArenaArtFX.*).

    Unlit and two-sided. Parameters: texture "Base", vector "Tint", scalars "Intensity", "Opacity",
    flipbook "Columns" / "Rows" / "Frame" (frame index, row-major), "TileU" / "TileV" (texture repeats along
    the quad) and "PanU" / "PanV" (repeats per second). The additive version adds Base.rgb * Tint * Intensity
    * Opacity (times Base.a when "UseAlpha" is 1); the translucent version uses Base.a * Opacity as opacity.
    """
    mat = get_or_create_material(name)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("disable_depth_test", False)
    set_usages(mat)

    columns = scalar_param(mat, "Columns", 1.0, -2400, -300)
    rows = scalar_param(mat, "Rows", 1.0, -2400, -200)
    frame = scalar_param(mat, "Frame", 0.0, -2400, -100)
    tile_u = scalar_param(mat, "TileU", 1.0, -2400, 50)
    tile_v = scalar_param(mat, "TileV", 1.0, -2400, 150)
    pan_u = scalar_param(mat, "PanU", 0.0, -2400, 250)
    pan_v = scalar_param(mat, "PanV", 0.0, -2400, 350)

    # tiled = uv * (TileU, TileV) + time * (PanU, PanV)
    tc = expr(mat, unreal.MaterialExpressionTextureCoordinate, -2200, 0)
    tile = expr(mat, unreal.MaterialExpressionAppendVector, -2200, 100)
    link(tile_u, tile, "A")
    link(tile_v, tile, "B")
    tiled = expr(mat, unreal.MaterialExpressionMultiply, -2050, 50)
    link(tc, tiled, "A")
    link(tile, tiled, "B")
    pan = expr(mat, unreal.MaterialExpressionAppendVector, -2200, 300)
    link(pan_u, pan, "A")
    link(pan_v, pan, "B")
    time = expr(mat, unreal.MaterialExpressionTime, -2200, 400)
    pan_t = expr(mat, unreal.MaterialExpressionMultiply, -2050, 300)
    link(pan, pan_t, "A")
    link(time, pan_t, "B")
    moved = expr(mat, unreal.MaterialExpressionAdd, -1900, 100)
    link(tiled, moved, "A")
    link(pan_t, moved, "B")

    # flipbook cell: col = fmod(floor(Frame), Columns), row = floor(floor(Frame) / Columns)
    cell = expr(mat, unreal.MaterialExpressionFloor, -2200, -100)
    link(frame, cell)
    col = expr(mat, unreal.MaterialExpressionFmod, -2050, -200)
    link(cell, col, "A")
    link(columns, col, "B")
    row_f = expr(mat, unreal.MaterialExpressionDivide, -2050, -100)
    link(cell, row_f, "A")
    link(columns, row_f, "B")
    row = expr(mat, unreal.MaterialExpressionFloor, -1950, -100)
    link(row_f, row)
    offset = expr(mat, unreal.MaterialExpressionAppendVector, -1850, -150)
    link(col, offset, "A")
    link(row, offset, "B")
    dims = expr(mat, unreal.MaterialExpressionAppendVector, -1850, -300)
    link(columns, dims, "A")
    link(rows, dims, "B")
    shifted = expr(mat, unreal.MaterialExpressionAdd, -1750, 0)
    link(moved, shifted, "A")
    link(offset, shifted, "B")
    uv = expr(mat, unreal.MaterialExpressionDivide, -1650, 0)
    link(shifted, uv, "A")
    link(dims, uv, "B")

    base = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -1450, 0, parameter_name="Base")
    default_tex = EAL.load_asset("/Engine/EngineResources/WhiteSquareTexture")
    if default_tex is not None:
        base.set_editor_property("texture", default_tex)
    link(uv, base, "UVs")

    tint = vec_param(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -1450, -300)
    intensity = scalar_param(mat, "Intensity", 1.0, -1450, 250)
    opacity = scalar_param(mat, "Opacity", 1.0, -1450, 350)

    pins = [("TexA", base, "RGBA"), ("TintColor", tint, ""), ("Intensity", intensity, ""), ("Opacity", opacity, "")]
    surface = """float3 S = saturate(U.G(TexA.rgb * TintColor) * saturate(Intensity));
"""
    if translucent:
        ue2_translucent_output(mat, surface + "float4 Classic = float4(TexA.rgb * TintColor * Intensity, TexA.a * Opacity);", pins)
    else:
        pins.append(("UseAlpha", scalar_param(mat, "UseAlpha", 0.0, -1450, 450), ""))
        ue2_additive_output(mat, surface + """float Fade = Opacity * lerp(1.0, TexA.a, UseAlpha);
float3 Classic = TexA.rgb * TintColor * Intensity * Fade;
S *= saturate(Fade);""", pins)
    finish_material(mat)


# =============================================================================
# Audio synthesis (pure Python)
# =============================================================================

def n_samples(seconds):
    return int(seconds * SAMPLE_RATE)


def silence(seconds):
    return [0.0] * n_samples(seconds)


def env_exp(n, decay, attack=0.002):
    """Exponential decay envelope. decay = time constant in seconds."""
    a = max(1, int(attack * SAMPLE_RATE))
    out = []
    for i in range(n):
        t = i / SAMPLE_RATE
        g = math.exp(-t / decay)
        if i < a:
            g *= i / a
        out.append(g)
    return out


def env_adsr(n, attack, decay, sustain, release):
    a = max(1, int(attack * SAMPLE_RATE))
    d = max(1, int(decay * SAMPLE_RATE))
    r = max(1, int(release * SAMPLE_RATE))
    out = []
    for i in range(n):
        if i < a:
            g = i / a
        elif i < a + d:
            g = 1.0 - (1.0 - sustain) * (i - a) / d
        else:
            g = sustain
        if i > n - r:
            g *= max(0.0, (n - i) / r)
        out.append(g)
    return out


def noise(n, rng):
    return [rng.uniform(-1.0, 1.0) for _ in range(n)]


def osc(n, freq, shape="sine", phase=0.0, fm=None):
    """Oscillator. freq: number or callable(t)->Hz. fm: optional list of per-sample Hz offsets."""
    out = []
    ph = phase
    for i in range(n):
        t = i / SAMPLE_RATE
        f = freq(t) if callable(freq) else freq
        if fm is not None:
            f += fm[i]
        ph += f / SAMPLE_RATE
        ph -= math.floor(ph)
        if shape == "sine":
            v = math.sin(2.0 * math.pi * ph)
        elif shape == "square":
            v = 1.0 if ph < 0.5 else -1.0
        elif shape == "saw":
            v = 2.0 * ph - 1.0
        elif shape == "tri":
            v = 4.0 * abs(ph - 0.5) - 1.0
        else:
            raise ValueError(shape)
        out.append(v)
    return out


def fm_osc(n, carrier, ratio, index):
    """2-operator FM. carrier: Hz or callable(t); index: number or callable(t)."""
    out = []
    pc = 0.0
    pm = 0.0
    for i in range(n):
        t = i / SAMPLE_RATE
        fc = carrier(t) if callable(carrier) else carrier
        idx = index(t) if callable(index) else index
        pm += fc * ratio / SAMPLE_RATE
        pm -= math.floor(pm)
        pc += fc / SAMPLE_RATE
        pc -= math.floor(pc)
        out.append(math.sin(2.0 * math.pi * pc + idx * math.sin(2.0 * math.pi * pm)))
    return out


def svf(x, cutoff, q=0.707, mode="lp"):
    """TPT state-variable filter. cutoff: Hz or callable(t)."""
    out = []
    ic1 = 0.0
    ic2 = 0.0
    k = 1.0 / max(q, 0.05)
    nyq = SAMPLE_RATE * 0.49
    static_g = None
    if not callable(cutoff):
        static_g = math.tan(math.pi * min(max(cutoff, 10.0), nyq) / SAMPLE_RATE)
    for i, v in enumerate(x):
        if static_g is None:
            fc = min(max(cutoff(i / SAMPLE_RATE), 10.0), nyq)
            g = math.tan(math.pi * fc / SAMPLE_RATE)
        else:
            g = static_g
        a1 = 1.0 / (1.0 + g * (g + k))
        a2 = g * a1
        a3 = g * a2
        v3 = v - ic2
        v1 = a1 * ic1 + a2 * v3
        v2 = ic2 + a2 * ic1 + a3 * v3
        ic1 = 2.0 * v1 - ic1
        ic2 = 2.0 * v2 - ic2
        if mode == "lp":
            out.append(v2)
        elif mode == "bp":
            out.append(v1)
        elif mode == "hp":
            out.append(v - k * v1 - v2)
        else:
            raise ValueError(mode)
    return out


def mul(a, b):
    if isinstance(b, (int, float)):
        return [x * b for x in a]
    return [x * y for x, y in zip(a, b)]


def mix(*parts, length=None):
    """Mix (signal, gain[, offset_seconds]) tuples."""
    if length is None:
        length = 0
        for p in parts:
            off = n_samples(p[2]) if len(p) > 2 else 0
            length = max(length, off + len(p[0]))
    out = [0.0] * length
    for p in parts:
        sig, gain = p[0], p[1]
        off = n_samples(p[2]) if len(p) > 2 else 0
        for i, v in enumerate(sig):
            j = off + i
            if j >= length:
                break
            out[j] += v * gain
    return out


def softclip(x, drive=1.0):
    return [math.tanh(v * drive) for v in x]


def finalize(x, peak=0.89):
    # Remove DC, short fades to avoid clicks, normalise.
    if not x:
        return x
    mean = sum(x) / len(x)
    x = [v - mean for v in x]
    fi = min(len(x), n_samples(0.0015))
    fo = min(len(x), n_samples(0.008))
    for i in range(fi):
        x[i] *= i / fi
    for i in range(fo):
        x[len(x) - 1 - i] *= i / fo
    m = max(abs(v) for v in x) or 1.0
    return [v * peak / m for v in x]


def write_wav(path, samples):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        frames = bytearray()
        for v in samples:
            iv = int(max(-1.0, min(1.0, v)) * 32767.0)
            frames += struct.pack("<h", iv)
        w.writeframes(bytes(frames))


def chime(freq, seconds, decay, rng=None, partials=((1.0, 1.0), (2.0, 0.35), (3.01, 0.15), (4.2, 0.08))):
    n = n_samples(seconds)
    out = [0.0] * n
    for ratio, amp in partials:
        o = osc(n, freq * ratio)
        e = env_exp(n, decay / ratio ** 0.5, attack=0.003)
        for i in range(n):
            out[i] += o[i] * e[i] * amp
    return out


def note(semitones_from_a4):
    return 440.0 * 2.0 ** (semitones_from_a4 / 12.0)


def exp_sweep(f0, f1, dur):
    def f(t):
        u = min(t / dur, 1.0)
        return f0 * (f1 / f0) ** u
    return f


# --- individual sounds --------------------------------------------------------

def snd_fire_hammer(rng):
    n = n_samples(0.55)
    thump = mul(osc(n, exp_sweep(140, 38, 0.25)), env_exp(n, 0.14))
    burst = mul(svf(noise(n, rng), exp_sweep(2500, 200, 0.2), 0.9), env_exp(n, 0.06))
    clank = mul(svf(noise(n, rng), 1800, 6.0, "bp"), env_exp(n, 0.03))
    return softclip(mix((thump, 1.0), (burst, 0.6), (clank, 0.5)), 1.6)


def snd_fire_rifle(rng):
    n = n_samples(0.28)
    crack = mul(svf(noise(n, rng), 1800, 0.7, "hp"), env_exp(n, 0.018, 0.0005))
    body = mul(svf(noise(n, rng), exp_sweep(3000, 400, 0.1)), env_exp(n, 0.05))
    thump = mul(osc(n, exp_sweep(180, 70, 0.08)), env_exp(n, 0.04))
    return softclip(mix((crack, 0.9), (body, 0.8), (thump, 0.7)), 1.4)


def snd_fire_goo(rng):
    n = n_samples(0.42)
    wob = lambda t: 260 * (1.0 - 0.55 * min(t / 0.3, 1.0)) * (1.0 + 0.18 * math.sin(2 * math.pi * 23 * t))
    blob = mul(fm_osc(n, wob, 0.5, lambda t: 2.5 * math.exp(-t / 0.12)), env_adsr(n, 0.01, 0.12, 0.4, 0.2))
    bubbles = mul(svf(noise(n, rng), lambda t: 500 + 400 * math.sin(2 * math.pi * 31 * t), 4.0, "bp"), env_exp(n, 0.12))
    return mix((blob, 0.8), (bubbles, 0.6))


def snd_fire_pulse(rng):
    n = n_samples(0.26)
    zap = mul(fm_osc(n, exp_sweep(1100, 380, 0.22), 1.5, lambda t: 4.0 * math.exp(-t / 0.05)), env_exp(n, 0.08, 0.001))
    hiss = mul(svf(noise(n, rng), 5000, 0.7, "hp"), env_exp(n, 0.02))
    return mix((zap, 1.0), (hiss, 0.25))


def snd_fire_beam(rng):
    n = n_samples(0.5)
    sweep = mul(osc(n, exp_sweep(2400, 260, 0.35), "saw"), env_exp(n, 0.16, 0.001))
    sweep = svf(sweep, exp_sweep(9000, 900, 0.4), 1.5)
    ring = mul(fm_osc(n, 660, 2.01, lambda t: 3.0 * math.exp(-t / 0.15)), env_exp(n, 0.2))
    crack = mul(svf(noise(n, rng), 3000, 0.7, "hp"), env_exp(n, 0.012, 0.0005))
    return mix((sweep, 0.7), (ring, 0.5), (crack, 0.6))


def snd_fire_link(rng):
    n = n_samples(0.3)
    vib = lambda t: 1.0 + 0.03 * math.sin(2 * math.pi * 17 * t)
    a = osc(n, lambda t: 220 * vib(t), "saw")
    b = osc(n, lambda t: 331 * vib(t), "saw")
    buzz = svf(mix((a, 0.6), (b, 0.5)), lambda t: 1800 + 900 * math.sin(2 * math.pi * 9 * t), 3.0)
    crackle = mul(svf(noise(n, rng), 6000, 0.7, "hp"), [0.3 + 0.7 * (rng.random() > 0.9) for _ in range(n)])
    return mul(mix((buzz, 0.9), (crackle, 0.15)), env_adsr(n, 0.01, 0.05, 0.8, 0.12))


def snd_fire_chaingun(rng):
    n = n_samples(0.11)
    crack = mul(svf(noise(n, rng), 2200, 0.8, "hp"), env_exp(n, 0.012, 0.0003))
    body = mul(svf(noise(n, rng), 1400), env_exp(n, 0.025))
    click = mul(osc(n, 3200, "square"), env_exp(n, 0.003, 0.0002))
    return softclip(mix((crack, 0.8), (body, 0.9), (click, 0.2)), 1.5)


def snd_fire_shard(rng):
    n = n_samples(0.38)
    burst = mul(svf(noise(n, rng), exp_sweep(6000, 600, 0.2)), env_exp(n, 0.05, 0.0005))
    metal = [0.0] * n
    for f, amp in ((523.0, 0.5), (1371.0, 0.4), (2217.0, 0.3), (3540.0, 0.2)):
        o = osc(n, f * rng.uniform(0.98, 1.02))
        e = env_exp(n, 0.06 + rng.random() * 0.05)
        for i in range(n):
            metal[i] += o[i] * e[i] * amp
    thump = mul(osc(n, exp_sweep(120, 50, 0.1)), env_exp(n, 0.06))
    return softclip(mix((burst, 0.9), (metal, 0.5), (thump, 0.8)), 1.3)


def snd_fire_rocket(rng):
    n = n_samples(0.7)
    whoosh = mul(svf(noise(n, rng), exp_sweep(300, 3500, 0.5), 1.2), env_adsr(n, 0.04, 0.2, 0.5, 0.35))
    thump = mul(osc(n, exp_sweep(110, 45, 0.15)), env_exp(n, 0.09))
    pop = mul(svf(noise(n, rng), 900), env_exp(n, 0.03))
    return softclip(mix((whoosh, 0.8), (thump, 0.9), (pop, 0.7)), 1.3)


def snd_fire_rail(rng):
    n = n_samples(0.85)
    crack = mul(svf(noise(n, rng), 1500, 0.7, "hp"), env_exp(n, 0.02, 0.0003))
    boom = mul(osc(n, exp_sweep(200, 55, 0.2)), env_exp(n, 0.12))
    tail = mul(svf(noise(n, rng), 4000, 0.7, "hp"), [(rng.random() > 0.93) * 1.0 for _ in range(n)])
    tail = mul(tail, env_exp(n, 0.25))
    zing = mul(fm_osc(n, exp_sweep(3000, 1200, 0.6), 0.5, 2.0), env_exp(n, 0.2))
    return softclip(mix((crack, 1.0), (boom, 0.9), (tail, 0.5), (zing, 0.25)), 1.5)


def explosion(rng, seconds, depth):
    n = n_samples(seconds)
    rumble = mul(svf(noise(n, rng), exp_sweep(2200 / depth, 120 / depth, seconds * 0.6), 0.8), env_exp(n, seconds * 0.28, 0.002))
    crack = mul(svf(noise(n, rng), 1200, 0.7, "hp"), env_exp(n, 0.03, 0.0005))
    sub = mul(osc(n, exp_sweep(75 / depth, 28, seconds * 0.4)), env_exp(n, seconds * 0.2, 0.003))
    debris = mul(svf(noise(n, rng), 2500, 2.0, "bp"),
                 [(rng.random() > 0.995) * 1.0 for _ in range(n)])
    debris = svf(debris, 3000)
    debris = mul(debris, env_exp(n, seconds * 0.35))
    return softclip(mix((rumble, 1.0), (crack, 0.5), (sub, 0.9), (debris, 0.8)), 1.8)


def snd_explosion(rng):
    return explosion(rng, 1.0, 1.0)


def snd_explosion_big(rng):
    return explosion(rng, 1.7, 1.6)


def snd_impact(rng):
    n = n_samples(0.16)
    thud = mul(osc(n, exp_sweep(220, 90, 0.05)), env_exp(n, 0.03))
    tick = mul(svf(noise(n, rng), 3000, 1.0, "bp"), env_exp(n, 0.01, 0.0003))
    return mix((thud, 0.8), (tick, 0.7))


def snd_pickup_health(rng):
    a = chime(note(3), 0.55, 0.25)   # C5
    b = chime(note(10), 0.45, 0.25)  # G5
    return mix((a, 0.7), (b, 0.7, 0.08))


def snd_pickup_shield(rng):
    n = n_samples(0.65)
    trem = [0.75 + 0.25 * math.sin(2 * math.pi * 14 * i / SAMPLE_RATE) for i in range(n)]
    tones = mix((osc(n, exp_sweep(note(-2), note(5), 0.4)), 0.5),
                (osc(n, exp_sweep(note(2), note(9), 0.4)), 0.4),
                (osc(n, exp_sweep(note(5), note(12), 0.4), "tri"), 0.3))
    shimmer = mul(svf(noise(n, rng), 7000, 3.0, "bp"), 0.15)
    return mul(mul(mix((tones, 1.0), (shimmer, 1.0)), trem), env_adsr(n, 0.04, 0.15, 0.7, 0.3))


def snd_pickup_weapon(rng):
    n = n_samples(0.18)
    clack = mul(svf(noise(n, rng), 2000, 3.0, "bp"), env_exp(n, 0.015, 0.0003))
    clack2 = mul(svf(noise(n, rng), 1300, 3.0, "bp"), env_exp(n, 0.02, 0.0003))
    c = chime(note(-2), 0.5, 0.18, partials=((1.0, 1.0), (2.76, 0.4), (5.4, 0.2)))
    return mix((clack, 0.9), (clack2, 0.8, 0.06), (c, 0.6, 0.05))


def snd_pickup_ammo(rng):
    n = n_samples(0.06)
    def click():
        return mul(svf(noise(n, rng), 2600, 4.0, "bp"), env_exp(n, 0.008, 0.0002))
    m = n_samples(0.08)
    return mix((click(), 1.0), (click(), 0.8, 0.07), (mul(osc(m, 1250), env_exp(m, 0.02)), 0.3, 0.1))


def snd_pickup_power(rng):
    parts = []
    for k, semi in enumerate((3, 7, 10, 15)):
        parts.append((chime(note(semi), 0.6, 0.22), 0.55, 0.07 * k))
    n = n_samples(0.95)
    sparkle = mul(svf(noise(n, rng), exp_sweep(3000, 10000, 0.9), 6.0, "bp"), env_adsr(n, 0.1, 0.3, 0.5, 0.4))
    parts.append((sparkle, 0.35))
    pad = mul(osc(n, note(-9), "tri"), env_adsr(n, 0.05, 0.3, 0.4, 0.4))
    parts.append((pad, 0.3))
    return mix(*parts)


def snd_jump(rng):
    n = n_samples(0.16)
    puff = mul(svf(noise(n, rng), 900, 1.0, "bp"), env_adsr(n, 0.01, 0.05, 0.3, 0.08))
    tone = mul(osc(n, exp_sweep(190, 300, 0.12)), env_exp(n, 0.05))
    return mix((puff, 0.7), (tone, 0.35))


def snd_dodge(rng):
    n = n_samples(0.32)
    whoosh = svf(noise(n, rng), lambda t: 400 + 2600 * math.sin(math.pi * min(t / 0.3, 1.0)), 2.0, "bp")
    return mul(whoosh, env_adsr(n, 0.05, 0.1, 0.6, 0.18))


def snd_land(rng):
    n = n_samples(0.2)
    thud = mul(osc(n, exp_sweep(110, 50, 0.1)), env_exp(n, 0.05))
    scuff = mul(svf(noise(n, rng), 700), env_exp(n, 0.04))
    return mix((thud, 1.0), (scuff, 0.6))


def snd_jump_pad(rng):
    n = n_samples(0.55)
    boing = mul(fm_osc(n, exp_sweep(140, 950, 0.45), 2.0, lambda t: 1.5 + 2.0 * math.exp(-t / 0.1)), env_adsr(n, 0.01, 0.2, 0.6, 0.2))
    whoosh = mul(svf(noise(n, rng), exp_sweep(500, 6000, 0.5), 1.5, "bp"), env_adsr(n, 0.05, 0.2, 0.5, 0.2))
    return mix((boing, 0.6), (whoosh, 0.5))


def vocal(rng, seconds, f0, f1, formants, breath=0.2):
    n = n_samples(seconds)
    src = osc(n, lambda t: (f0 + (f1 - f0) * min(t / seconds, 1.0)) * (1.0 + 0.02 * math.sin(2 * math.pi * 6 * t)), "saw")
    src = mix((src, 1.0), (noise(n, rng), breath))
    out = [0.0] * n
    for fc, q, g in formants:
        f = svf(src, fc, q, "bp")
        for i in range(n):
            out[i] += f[i] * g
    return out


def snd_hurt(rng):
    v = vocal(rng, 0.28, 170, 120, ((650, 5.0, 1.0), (1100, 6.0, 0.6), (2500, 8.0, 0.3)), 0.3)
    return mul(v, env_adsr(len(v), 0.01, 0.08, 0.6, 0.15))


def snd_death(rng):
    v = vocal(rng, 0.95, 160, 70, ((700, 5.0, 1.0), (1150, 6.0, 0.5), (2600, 8.0, 0.25)), 0.4)
    n = len(v)
    body = mul(svf(noise(n, rng), 300), env_exp(n, 0.1))
    return mul(mix((v, 1.0), (body, 0.4, 0.55)), env_adsr(n, 0.02, 0.3, 0.6, 0.45))


def snd_hit(rng):
    n = n_samples(0.09)
    return mix((mul(osc(n, 1800, "tri"), env_exp(n, 0.025, 0.0005)), 0.8),
               (mul(osc(n, 2700), env_exp(n, 0.015, 0.0005)), 0.4))


def snd_weapon_switch(rng):
    n = n_samples(0.05)
    def clk(fc):
        return mul(svf(noise(n, rng), fc, 5.0, "bp"), env_exp(n, 0.007, 0.0002))
    slide = mul(svf(noise(n_samples(0.08), rng), 1500, 1.0, "bp"), 0.12)
    return mix((clk(2400), 1.0), (slide, 1.0, 0.03), (clk(1600), 0.9, 0.12))


def two_tone(f_a, f_b, each, gap, reps, shape="square", cutoff=3000):
    parts = []
    t = 0.0
    for r in range(reps):
        for f in (f_a, f_b):
            n = n_samples(each)
            s = mul(svf(osc(n, f, shape), cutoff), env_adsr(n, 0.005, 0.03, 0.7, 0.03))
            parts.append((s, 0.6, t))
            t += each + gap
    return mix(*parts)


def snd_flag_taken(rng):
    return two_tone(note(2), note(9), 0.13, 0.02, 3, "square", 2500)


def snd_flag_captured(rng):
    parts = []
    seq = [(note(-2), 0.0), (note(2), 0.12), (note(5), 0.24), (note(10), 0.4)]
    for f, t in seq:
        d = 0.8 if t >= 0.4 else 0.3
        n = n_samples(d)
        s = mix((osc(n, f, "saw"), 0.5), (osc(n, f * 1.005, "saw"), 0.5), (osc(n, f * 2, "sine"), 0.3))
        s = svf(s, 3500, 0.8)
        parts.append((mul(s, env_adsr(n, 0.01, 0.1, 0.6, 0.3 if d > 0.5 else 0.08)), 0.5, t))
    return mix(*parts)


def snd_flag_returned(rng):
    return two_tone(note(9), note(2), 0.18, 0.03, 1, "tri", 4000)


def snd_combo(rng):
    n = n_samples(0.85)
    a = osc(n, exp_sweep(110, 880, 0.6), "saw")
    b = osc(n, exp_sweep(111.5, 892, 0.6), "saw")
    s = svf(mix((a, 0.5), (b, 0.5)), exp_sweep(400, 6000, 0.6), 4.0)
    sparkle = mul(svf(noise(n, rng), 8000, 4.0, "bp"), env_adsr(n, 0.3, 0.2, 0.6, 0.3))
    return mul(mix((s, 1.0), (sparkle, 0.3)), env_adsr(n, 0.02, 0.4, 0.7, 0.3))


def snd_menu_move(rng):
    n = n_samples(0.05)
    return mul(osc(n, 1500, "tri"), env_exp(n, 0.012, 0.0005))


def snd_menu_select(rng):
    n = n_samples(0.08)
    a = mul(osc(n, 990, "tri"), env_exp(n, 0.03, 0.0005))
    b = mul(osc(n, 1480, "tri"), env_exp(n, 0.03, 0.0005))
    return mix((a, 0.8), (b, 0.8, 0.06))


def snd_respawn(rng):
    n = n_samples(0.75)
    rise = mul(fm_osc(n, exp_sweep(200, 1200, 0.6), 1.5, 1.2), env_adsr(n, 0.1, 0.3, 0.6, 0.3))
    shimmer = mul(svf(noise(n, rng), exp_sweep(1000, 9000, 0.7), 5.0, "bp"), env_adsr(n, 0.2, 0.2, 0.5, 0.3))
    return mix((rise, 0.6), (shimmer, 0.4))


def snd_empty(rng):
    n = n_samples(0.08)
    click = mul(svf(noise(n, rng), 3500, 6.0, "bp"), env_exp(n, 0.006, 0.0002))
    tone = mul(osc(n, 600, "square"), env_exp(n, 0.008))
    return mix((click, 1.0), (svf(tone, 2000), 0.15))


def snd_countdown(rng):
    n = n_samples(0.22)
    s = mix((osc(n, 880), 0.8), (osc(n, 1760), 0.2))
    return mul(s, env_adsr(n, 0.005, 0.05, 0.7, 0.08))


def snd_spree(rng):
    n = n_samples(0.85)
    chord = [0.0] * n
    for semi in (-9, -5, -2, 3):
        f = note(semi)
        for det in (0.997, 1.003):
            o = osc(n, f * det, "saw")
            for i in range(n):
                chord[i] += o[i]
    chord = svf(chord, exp_sweep(5000, 1200, 0.8), 1.0)
    hit = mul(svf(noise(n, rng), 3000, 0.7, "hp"), env_exp(n, 0.03))
    return mul(mix((chord, 0.25), (hit, 0.5)), env_adsr(n, 0.005, 0.25, 0.55, 0.35))


SOUNDS = [
    ("S_Fire_Hammer", snd_fire_hammer),
    ("S_Fire_Rifle", snd_fire_rifle),
    ("S_Fire_Goo", snd_fire_goo),
    ("S_Fire_Pulse", snd_fire_pulse),
    ("S_Fire_Beam", snd_fire_beam),
    ("S_Fire_Link", snd_fire_link),
    ("S_Fire_Chaingun", snd_fire_chaingun),
    ("S_Fire_Shard", snd_fire_shard),
    ("S_Fire_Rocket", snd_fire_rocket),
    ("S_Fire_Rail", snd_fire_rail),
    ("S_Explosion", snd_explosion),
    ("S_ExplosionBig", snd_explosion_big),
    ("S_Impact", snd_impact),
    ("S_Pickup_Health", snd_pickup_health),
    ("S_Pickup_Shield", snd_pickup_shield),
    ("S_Pickup_Weapon", snd_pickup_weapon),
    ("S_Pickup_Ammo", snd_pickup_ammo),
    ("S_Pickup_Power", snd_pickup_power),
    ("S_Jump", snd_jump),
    ("S_Dodge", snd_dodge),
    ("S_Land", snd_land),
    ("S_JumpPad", snd_jump_pad),
    ("S_Hurt", snd_hurt),
    ("S_Death", snd_death),
    ("S_Hit", snd_hit),
    ("S_WeaponSwitch", snd_weapon_switch),
    ("S_Flag_Taken", snd_flag_taken),
    ("S_Flag_Captured", snd_flag_captured),
    ("S_Flag_Returned", snd_flag_returned),
    ("S_Combo", snd_combo),
    ("S_MenuMove", snd_menu_move),
    ("S_MenuSelect", snd_menu_select),
    ("S_Respawn", snd_respawn),
    ("S_Empty", snd_empty),
    ("S_Countdown", snd_countdown),
    ("S_Spree", snd_spree),
]


def build_audio():
    tmp = tempfile.mkdtemp(prefix="openut2k4_audio_")
    try:
        tasks = []
        for idx, (name, fn) in enumerate(SOUNDS):
            rng = random.Random(0x2026 + idx * 7919)  # deterministic output
            samples = finalize(fn(rng))
            path = os.path.join(tmp, name + ".wav")
            write_wav(path, samples)
            task = unreal.AssetImportTask()
            task.set_editor_property("filename", path)
            task.set_editor_property("destination_path", AUDIO_DIR)
            task.set_editor_property("destination_name", name)
            task.set_editor_property("automated", True)
            task.set_editor_property("replace_existing", True)
            task.set_editor_property("save", True)
            tasks.append((name, task, len(samples)))
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([t for _, t, _ in tasks])
        for name, task, count in tasks:
            asset_path = "%s/%s" % (AUDIO_DIR, name)
            imported = list(task.get_editor_property("imported_object_paths") or [])
            asset = EAL.load_asset(asset_path) if EAL.does_asset_exist(asset_path) else None
            if asset is None or not isinstance(asset, unreal.SoundWave):
                error("sound import failed: %s (imported=%s)" % (asset_path, imported))
                continue
            EAL.save_loaded_asset(asset, only_if_is_dirty=False)
            log("sound %s (%.2f s)" % (asset_path, count / float(SAMPLE_RATE)))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)



# =============================================================================
# Masters for UT2004 content (our own material graphs, no UT2004 data)
# =============================================================================

def ue2_small_particles(mat, share):
    """TSR works over several frames and smears what is small on the screen and moves. ArenaEmitters marks such particles (share: UV 2,
    whose y is 1), and once more where they were a frame ago (y is 2, those show nothing): where the velocities of translucent things
    are written they say that they come from far outside the picture, so TSR has nothing older for these pixels. What is not to be
    drawn shrinks to a point at the eye."""
    mat.set_editor_property("output_translucent_velocity", True)
    mat.set_editor_property("always_evaluate_world_position_offset", True)
    switch = expr(mat, unreal.MaterialExpressionPreviousFrameSwitch, -500, 2000)
    for pin, offset, y in (("Current Frame", "Share.y > 0.5 ? float3(0, 0, 0) : -GetTranslatedWorldPosition(Parameters)", 1900),
                           ("Previous Frame", "ResolvedView.ViewRight * (-20.0 * max(dot(GetTranslatedWorldPosition(Parameters), "
                                              "ResolvedView.ViewForward), 1.0))", 2100)):
        link(custom(mat, "UE2 small, " + pin.lower(), "#ifdef STEREO_MOTION_VECTORS\nreturn %s;\n#else\n"
                    "return Share.y < 1.5 ? float3(0, 0, 0) : -GetTranslatedWorldPosition(Parameters);\n#endif" % offset,
                    3, [("Share", share, "")], -800, y), switch, pin)
    to_prop(switch, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)


def build_particle_material(name, blend, on_top=False, two_sided=True):
    """UE2 particle material for Source/OpenUT2k4/ArenaEmitters.* (sprites and, with two_sided False, meshes), unlit: S = texture
    "Base" (UV 0) x vertex colour x "Tint". With "Frames" 1 the picture at UV 1 fades in, UV 2 x is its share; UV 2 y: see
    ue2_small_particles.

    "add": S + scene, with "Screen" 1 (PTDS_Brighten) and on_top (light coronas: drawn over everything but the own weapon, their
    visibility is traced) S + scene x (1 - S), with "ByAlpha" 1 (STY_Additive) S x the texture's alpha + scene. "alpha": alpha = that of the
    texture x that of the vertex colour; "Solid" 1 (PTDS_Regular) without the texture's, "Premultiplied" 1 (PTDS_AlphaModulate)
    S + scene x (1 - alpha), "Cut" 1 (STY_Masked) opaque where alpha is at least 0.5. "mod": 2 x scene x the texture,
    which the vertex alpha fades to the vertex colour. "darken": scene x (1 - S)."""
    mat = get_or_create_material(name)
    if blend in ("mod", "darken"):
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MODULATE)
        before_dof(mat)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", two_sided)
    mat.set_editor_property("disable_depth_test", on_top)
    set_usages(mat)

    def coordinate(index, y):
        return expr(mat, unreal.MaterialExpressionTextureCoordinate, -1600, y, coordinate_index=index)

    vc = expr(mat, unreal.MaterialExpressionVertexColor, -1400, 300)
    pins = [("First", texture_param(mat, "Base", -1400, 0, coordinate(0, 0)), "RGBA"), ("Colour", vc, ""), ("Alpha", vc, "A"),
            ("Tint", vec_param(mat, "Tint", (1.0, 1.0, 1.0, 1.0), -1400, 500), "RGBA"), ue2_srgb(mat, -1400, 650)]
    mat.set_editor_property("output_translucent_velocity", False)
    mat.set_editor_property("always_evaluate_world_position_offset", False)
    if two_sided and not on_top:
        ue2_small_particles(mat, coordinate(2, 2000))
    if not on_top:
        pins += [("Following", texture_param(mat, "Base", -1400, 150, coordinate(1, 150)), "RGBA"), ("Share", coordinate(2, 300), ""),
                 ("Frames", scalar_param(mat, "Frames", 0.0, -1400, 450), "")]
    # (the vertex colour is UE2's own: gamma values)
    source = ("float4 TexA = First;\n" if on_top else "float4 TexA = lerp(First, Following, saturate(Frames * Share.x));\n") + (
        "float3 TexG = U.T(TexA.rgb, SRGB, 1u);\nfloat4 Tone = float4(Colour, Alpha) * Tint;\nfloat3 S = saturate(TexG * Tone.rgb);\n")
    if blend in ("mod", "darken"):
        pins += [("Fog", ue2_fog(mat, -1100, 600), ""), ("Baked", ue2_global(mat, "Baked", -1100, 1400), "")]
        covered = ("Covered", ue2_covered(mat, -1100, 1700, True), "")
        code = UE2_GAMMA + source + "float3 F = %s;\nfloat3 Classic = U.L(saturate(F));\n" % (
            "2.0 * lerp(0.5, lerp(Tone.rgb, TexG, Tone.a), 1.0 - Fog.a)" if blend == "mod" else "1.0 - S * Tone.a * (1.0 - Fog.a)")
        if blend == "mod":
            ue2_modulate_output(mat, code, pins, custom(mat, "UE2 not covered", UE2_CLIP_COVERED + "return 0.5;", 1, [covered], -300, 150))
        else:
            to_prop(custom(mat, "UE2 darken", code + UE2_CLIP_COVERED + "return lerp(Classic, F, Baked);", 3, pins + [covered], -800, 0),
                    unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    else:
        pins.append(("Intensity", scalar_param(mat, "Intensity", 1.0, -1400, 750), ""))
        if blend == "add":
            code = source + "%sS *= Tone.a * saturate(Intensity);\nfloat3 Classic = U.L(TexG) * Tone.rgb * (Tone.a * Intensity);\n" % (
                "clip(0.5 - Own.r);\n" if on_top else "Tone.a *= lerp(1.0, TexA.a, ByAlpha);\n")
            if on_top:
                pins += [("Own", scene_texture(mat, unreal.SceneTextureId.PPI_IS_FIRST_PERSON, -1400, 850), "")]
            else:
                code += "if (Screen < 0.5) Weight = -1.0;\n"
                pins += [("Screen", scalar_param(mat, "Screen", 0.0, -1400, 850), ""), ("ByAlpha", scalar_param(mat, "ByAlpha", 0.0, -1400, 950), "")]
            ue2_additive_output(mat, code, pins, not on_top)
        else:
            ue2_translucent_output(mat, source + "float4 Classic = float4(U.L(TexG) * Tone.rgb * Intensity, max(TexA.a, Solid) * Tone.a);\n"
                                   "Classic.a = lerp(Classic.a, step(0.5, Classic.a), Cut);\nPremultiplied = PremultipliedColor;",
                                   pins + [("PremultipliedColor", scalar_param(mat, "Premultiplied", 0.0, -1400, 850), ""),
                                           ("Solid", scalar_param(mat, "Solid", 0.0, -1400, 950), ""), ("Cut", scalar_param(mat, "Cut", 0.0, -1400, 1050), "")])
    finish_material(mat)


def build_sky_face_material():
    """Unlit opaque face of the UE2 3D sky box cube (Source/OpenUT2k4/ArenaSkybox.*): texture "Base" (a render
    target with one face of the sky zone capture), UV 0, scalar "Intensity"."""
    mat = get_or_create_material("M_ArenaSkyFace")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    set_usages(mat)
    tc = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1000, 0)
    base = expr(mat, unreal.MaterialExpressionTextureSampleParameter2D, -800, 0, parameter_name="Base")
    default_tex = EAL.load_asset("/Engine/EngineResources/WhiteSquareTexture")
    if default_tex is not None:
        base.set_editor_property("texture", default_tex)
    link(tc, base, "UVs")
    intensity = scalar_param(mat, "Intensity", 1.0, -800, 300)
    lit = expr(mat, unreal.MaterialExpressionMultiply, -500, 0)
    link(base, lit, "A", "RGB")
    link(intensity, lit, "B")
    to_prop(lit, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish_material(mat)


def ue2_uv(mat, tc=None):
    """UE2 texture coordinates (tc: UV 0 of the mesh by default): TexScaler / TexRotator / TexPanner in one transform.

    uv' = (u a + v c + e, u b + v d + f) + frac(time * pan); UVTransform = (a, b, c, d), UVOffsetPan = (e, f, pan u, pan v)"""
    tc = tc or expr(mat, unreal.MaterialExpressionTextureCoordinate, -2100, 0)
    xf = vec_param(mat, "UVTransform", (1.0, 0.0, 0.0, 1.0), -2100, 150)
    op = vec_param(mat, "UVOffsetPan", (0.0, 0.0, 0.0, 0.0), -2100, 350)
    u = expr(mat, unreal.MaterialExpressionComponentMask, -1850, -50, r=True, g=False, b=False, a=False)
    v = expr(mat, unreal.MaterialExpressionComponentMask, -1850, 50, r=False, g=True, b=False, a=False)
    link(tc, u)
    link(tc, v)

    def pair(src, x, y, first, second):
        a = expr(mat, unreal.MaterialExpressionAppendVector, x, y)
        link(src, a, "A", first)
        link(src, a, "B", second)
        return a

    ab = pair(xf, -1850, 150, "R", "G")
    cd = pair(xf, -1850, 250, "B", "A")
    ef = pair(op, -1850, 350, "R", "G")
    pan = pair(op, -1850, 450, "B", "A")
    ua = expr(mat, unreal.MaterialExpressionMultiply, -1600, 0)
    link(u, ua, "A")
    link(ab, ua, "B")
    vc = expr(mat, unreal.MaterialExpressionMultiply, -1600, 150)
    link(v, vc, "A")
    link(cd, vc, "B")
    lin = expr(mat, unreal.MaterialExpressionAdd, -1450, 50)
    link(ua, lin, "A")
    link(vc, lin, "B")
    off = expr(mat, unreal.MaterialExpressionAdd, -1300, 100)
    link(lin, off, "A")
    link(ef, off, "B")
    tm = expr(mat, unreal.MaterialExpressionTime, -1600, 450)
    pt = expr(mat, unreal.MaterialExpressionMultiply, -1450, 400)
    link(tm, pt, "A")
    link(pan, pt, "B")
    pf = expr(mat, unreal.MaterialExpressionFrac, -1300, 400)
    link(pt, pf)
    uv = expr(mat, unreal.MaterialExpressionAdd, -1150, 150)
    link(off, uv, "A")
    link(pf, uv, "B")
    return uv


def ue2_texture(mat, uv, x, y, mip=None, split=False):
    """The surface's texture times "Tint" as UE2 gamma values (rgb) and its alpha (a). A MaterialSequence fades from
    "Base" to "Base2" with "SeqBlend" (0 to 1). split: also returns the share of Base2 in it, which UE2 does not light."""
    base = texture_param(mat, "Base", x - 300, y, uv, mip)
    base2 = texture_param(mat, "Base2", x - 300, y + 250, uv, mip)
    tint = vec_param(mat, "Tint", (1.0, 1.0, 1.0, 1.0), x - 300, y - 250)
    blend = scalar_param(mat, "SeqBlend", 0.0, x - 300, y + 500)
    srgb = ue2_srgb(mat, x - 300, y + 600)
    code = UE2_GAMMA + """float4 t = lerp(float4(U.T(TexA.rgb, SRGB, 1u), TexA.a), float4(U.T(TexB.rgb, SRGB, 2u), TexB.a), Blend);
return float4(saturate(t.rgb * U.G(TintColor)), t.a);"""
    whole = custom(mat, "UE2 texture", code, 4, [("TexA", base, "RGBA"), ("TexB", base2, "RGBA"), ("Blend", blend, ""),
                                                 ("TintColor", tint, ""), srgb], x, y)
    if not split:
        return whole
    unlit = custom(mat, "UE2 next in the sequence", UE2_GAMMA + "return U.T(TexB.rgb, SRGB, 2u) * U.G(TintColor) * Blend * (1.0 - SeqLit);", 3,
                   [("TexB", base2, "RGBA"), ("Blend", blend, ""), ("TintColor", tint, ""), srgb,
                    ("SeqLit", scalar_param(mat, "SeqLit", 0.0, x - 300, y + 550), "")], x, y + 200)
    return whole, unlit


def ue2_detail(mat, uv, x, y):
    """The detail texture of a texture or Shader as gamma values (rgb): UE2 multiplies the lit surface with 2 * detail, at any
    distance. "DetailScale" = (u, v: repeats over the coordinates, 0: none; z 1: of the texture as "Base" shows it (uv), 0: of
    the mesh, which is what a Shader uses whatever its diffuse texture does, 2: the mesh's second UV set, 3: a corner)."""
    scale = vec_param(mat, "DetailScale", (0.0, 0.0, 0.0, 0.0), x - 900, y)
    code = UE2_GAMMA + """if (Scale.x == 0.0)
	return 0.5;
const float2 At = (Scale.z > 2.5 ? 0.0 : Scale.z > 1.5 ? TC1 : lerp(TC, UV, Scale.z)) * Scale.xy;
uint W, H;
Tex.GetDimensions(W, H);
// (UE2 filters it alike in all directions, which is what lets it vanish on floors; the bias is that of the upscaler, without
// what it adds to sharpen)
const float2 Px = DDX(At) * float2(W, H), Py = DDY(At) * float2(W, H);
const float Mip = 0.5 * log2(max(max(dot(Px, Px), dot(Py, Py)), 1e-8)) + min(View.MaterialTextureMipBias + 0.3, 0.0);
return U.T(Texture2DSampleLevel(Tex, TexSampler, At, Mip).rgb, SRGB, 128u);"""
    return custom(mat, "UE2 detail", code, 3,
                  [("Tex", texture_object(mat, "Detail", x - 350, y), ""), ("TC", expr(mat, unreal.MaterialExpressionTextureCoordinate, x - 900, y + 200), ""),
                   ("TC1", expr(mat, unreal.MaterialExpressionTextureCoordinate, x - 900, y + 300, coordinate_index=1), ""), ("UV", uv, ""), ("Scale", scale, "RGBA"), ue2_srgb(mat, x - 350, y + 300)], x, y)


UE2_LAYERS = 4  # textures besides "Base"
UE2_OPS = 8


def ue2_program(mat, tex, light, detail, x, y, tc=None, alpha=None, unlit=None, behind=False):
    """A UE2 material with several stages (Shader, Combiner, TexEnvMap, ColorModifier...), calculated like UE2 did. The
    runtime content provider compiles the material into a small program (ArenaMaterialProgram.*):

    registers 0: "Base" (tex), 1-4: textures "Layer1".."Layer4", 5: "Cube", 6, 7: constants "Const0", "Const1", 8: the light (its alpha: alpha),
    9: ones, 10-17: results of "Op0".."Op7", 18: zeros, 19: the detail texture. Op = (operation + 16 * alpha operation, A, B, mask register + 1,
    negative: inverted). Operations 1, 2, 3: A * B * 1, 2, 4; 4: A + B * mask; 5: B - A; 6: lerp(A, B, mask);
    7: B + B alpha * A; 8: A * mask; 9: A * B * 2, on an unlit surface (unlit) A * B. Alpha 0: A's, 1: B's, 2: the mask, 3: A * B, 4: A + B. "Output" = colour and alpha register, and (behind) that
    of a second colour, the output "Behind", and the register + 1 of a third one, which is half of the output "Limit" (0: that is 1).

    "LayerSource": coordinates of the layers, 0: UV 0 with "UVTransform<i>", "UVOffsetPan<i>"; 1: TexEnvMap, camera space, with the
    same transform; 2: TexEnvMap, world space, which UE2 broke for flat textures: they show one corner; 3: like 0 with UV 1; 4: like 1,
    projected. "CubeCamera": the cube map's space, 0: the world, 1: the camera, 2: a cube map without a TexEnvMap, whose direction are
    the mesh's texture coordinates (u, v, 0). "CubeTurn<row>": the matrix of the modifiers around the cube map. The reflected view
    direction is calculated per vertex, like UE2 did. (What modifiers do to reflections: ArenaMaterialProgram.cpp.)
    tc: the coordinates to use instead of the mesh's. Returns the colour (rgb, gamma values) and alpha (a)."""
    normal = ue2_normal(mat, x - 2700, y)
    vertex = expr(mat, unreal.MaterialExpressionWorldPosition, x - 2700, y + 100,
                  world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS)
    world = expr(mat, unreal.MaterialExpressionVertexInterpolator, x - 2100, y)
    link(custom(mat, "UE2 reflection", "return reflect(normalize(Pos), normalize(N));", 3, [("N", normal, ""), ("Pos", vertex, "")],
                x - 2400, y), world)
    view = custom(mat, "UE2 reflection in view space",
                  "return float3(dot(R, ResolvedView.ViewRight), dot(R, ResolvedView.ViewUp), dot(R, ResolvedView.ViewForward));", 3,
                  [("R", world, "")], x - 1900, y)
    source = vec_param(mat, "LayerSource", (0.0, 0.0, 0.0, 0.0), x - 2100, y + 200)
    tc1 = tc or expr(mat, unreal.MaterialExpressionTextureCoordinate, x - 2100, y + 450, coordinate_index=1)
    tc = tc or expr(mat, unreal.MaterialExpressionTextureCoordinate, x - 2100, y + 400)
    time = expr(mat, unreal.MaterialExpressionTime, x - 2100, y + 500)
    pins = [("T0", tex, ""), ("Light", light, ""), ("Detail", detail, ""),
            ("LightAlpha", alpha or expr(mat, unreal.MaterialExpressionConstant, x - 1300, y + 4600, r=1.0), ""),
            ("Unlit", unlit or expr(mat, unreal.MaterialExpressionConstant, x - 1300, y + 4700, r=0.0), "")]
    for i in range(1, UE2_LAYERS + 1):
        yy = y + 600 + 350 * i
        uv = custom(mat, "UE2 coordinates %d" % i, """if (Source > 1.5 && Source < 2.5)
	return float3(0.0, 1.0, 0.0);
if (Source < 0.5 || (Source > 2.5 && Source < 3.5))
{
	const float2 UV = Source > 2.5 ? TC1 : TC;
	return float3(UV.x * Xf.xy + UV.y * Xf.zw + Off.xy + frac(T * Off.zw), 0.0);
}
const bool bProjected = Source > 3.5;
const float Z = bProjected ? (abs(R.z) < 1e-4 ? 1e-4 : R.z) : R.z + 1.0;
const float2 E = (R.x * Xf.xy + R.y * Xf.zw + (Off.xy + T * Off.zw) * Z) / (bProjected ? Z : 1.0);
return float3(E.x, 1.0 - E.y, 0.0);""", 3,
                    [("Source", source, "RGBA"[i - 1]), ("R", view, ""), ("TC", tc, ""), ("TC1", tc1, ""), ("T", time, ""),
                     ("Xf", vec_param(mat, "UVTransform%d" % i, (1.0, 0.0, 0.0, 1.0), x - 2100, yy), "RGBA"),
                     ("Off", vec_param(mat, "UVOffsetPan%d" % i, (0.0, 0.0, 0.0, 0.0), x - 2100, yy + 150), "RGBA")], x - 1700, yy)
        pins.append(("T%d" % i, texture_param(mat, "Layer%d" % i, x - 1300, yy, mask(mat, uv, "rg", x - 1500, yy)), "RGBA"))
    cube_uv = custom(mat, "UE2 cube map", """if (Space > 1.5)
	return float3(TC, 0.0);
if (Space > 0.5)
	return R.x * M0 + R.y * M1 + R.z * M2 + float3(M2.xy, 0.0);
float3 World = dot(R, M0) * ResolvedView.ViewRight + dot(R, M1) * ResolvedView.ViewUp + dot(R, M2) * ResolvedView.ViewForward;
if (""" + ue2_kind("P") + """ == 5u) // (the world of the sky zone)
	World += 2.0 * cross(Turn.xyz, cross(Turn.xyz, World) + Turn.w * World);
return World;""", 3,
                     [("R", view, ""), ("TC", tc, ""), ("Space", scalar_param(mat, "CubeCamera", 0.0, x - 2100, y + 2400), ""),
                      ("P", ue2_data(mat, 1, x - 2100, y + 2500), "RGBA"), ("Turn", ue2_global(mat, "SkyTurn", x - 2100, y + 2600), "")]
                     + [("M%d" % i, vec_param(mat, "CubeTurn%d" % i, tuple(1.0 if k == i else 0.0 for k in range(3)) + (0.0,), x - 2400, y + 2400 + 100 * i), "")
                        for i in range(3)], x - 1700, y + 2400)
    cube = expr(mat, unreal.MaterialExpressionTextureSampleParameterCube, x - 1300, y + 2400, parameter_name="Cube")
    default_cube = unreal.load_asset("/Engine/EngineResources/DefaultTextureCube")
    if default_cube is not None:
        cube.set_editor_property("texture", default_cube)
    link(cube_uv, cube, "UVs")
    pins += [("T5", cube, "RGBA"), ("K0", vec_param(mat, "Const0", (1.0, 1.0, 1.0, 1.0), x - 1300, y + 2600), "RGBA"),
             ("K1", vec_param(mat, "Const1", (1.0, 1.0, 1.0, 1.0), x - 1300, y + 2800), "RGBA")]
    pins += [("O%d" % i, vec_param(mat, "Op%d" % i, (0.0, 0.0, 0.0, 0.0), x - 1300, y + 3000 + 150 * i), "RGBA") for i in range(UE2_OPS)]
    pins.append(("Out", vec_param(mat, "Output", (0.0, 0.0, 0.0, 0.0), x - 1300, y + 4300), "RGBA"))
    pins.append(ue2_srgb(mat, x - 1300, y + 4500))
    names = ["Layer%d" % i for i in range(1, UE2_LAYERS + 1)] + ["Cube"]
    samples = "".join("R[%d] = float4(U.T(T%d.rgb, SRGB, %du), T%d.a);\n" % (i + 1, i + 1, UE2_SRGB[n], i + 1) for i, n in enumerate(names))
    code = UE2_GAMMA + """float4 R[20];
R[0] = T0;
""" + samples + """R[6] = K0;
R[7] = K1;
R[8] = float4(Light.rgb, LightAlpha);
R[9] = 1.0;
R[10] = R[11] = R[12] = R[13] = R[14] = R[15] = R[16] = R[17] = R[18] = 0.0;
R[19] = float4(Detail, 1.0);
const float4 Ops[8] = { O0, O1, O2, O3, O4, O5, O6, O7 };
for (int i = 0; i < 8; ++i)
{
	const int Code = int(Ops[i].x + 0.5), Op = Code & 15, AlphaOp = Code >> 4;
	if (Op == 0)
		break;
	const float4 A = R[int(Ops[i].y + 0.5)], B = R[int(Ops[i].z + 0.5)];
	float M = R[max(int(abs(Ops[i].w) + 0.5) - 1, 0)].a;
	if (Ops[i].w < 0.0)
		M = 1.0 - M;
	float3 C;
	if (Op <= 3)
		C = A.rgb * B.rgb * (Op == 1 ? 1.0 : Op == 2 ? 2.0 : 4.0);
	else if (Op == 4)
		C = A.rgb + B.rgb * M;
	else if (Op == 5)
		C = B.rgb - A.rgb;
	else if (Op == 6)
		C = lerp(A.rgb, B.rgb, M);
	else if (Op == 7)
		C = B.rgb + B.a * A.rgb;
	else if (Op == 9)
		C = A.rgb * B.rgb * (2.0 - Unlit);
	else
		C = A.rgb * M;
	R[10 + i] = float4(saturate(C), saturate(AlphaOp == 0 ? A.a : AlphaOp == 1 ? B.a : AlphaOp == 2 ? M : AlphaOp == 3 ? A.a * B.a : A.a + B.a));
}
""" + ("Behind = R[int(Out.z + 0.5)].rgb;\nLimit = Out.w > 0.5 ? min(R[int(Out.w - 0.5)].rgb * 2.0, 1.0) : 1.0;\n" if behind else "") + "return float4(R[int(Out.x + 0.5)].rgb, R[int(Out.y + 0.5)].a);"
    program = custom(mat, "UE2 program", code, 4, pins, x, y)
    if behind:
        outputs = []
        for name in ("Behind", "Limit"):
            output = unreal.CustomOutput()
            output.set_editor_property("output_name", name)
            output.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
            outputs.append(output)
        program.set_editor_property("additional_outputs", outputs)
    return program


def ue2_base_uv(mat):
    """The texture coordinates of the texture "Base"."""
    # "BaseUV" 1: the texture uses the mesh's second UV set (the second texture of a UE2 actor), 2: one corner everywhere
    return ue2_uv(mat, custom(mat, "UE2 UV set", "return BaseUV > 1.5 ? 0.0 : BaseUV > 0.5 ? TC1 : TC;", 2,
                            [("BaseUV", scalar_param(mat, "BaseUV", 0.0, -2600, -100), ""),
                             ("TC", expr(mat, unreal.MaterialExpressionTextureCoordinate, -2600, 0), ""),
                             ("TC1", expr(mat, unreal.MaterialExpressionTextureCoordinate, -2600, 100, coordinate_index=1), "")], -2350, 0))


def ue2_decoration_light(mat, grown, x, y):
    """The light of the suns on a decoration (the colour of the terrain comes on top)."""
    return custom(mat, "UE2 light", "return float4(Grown.www, 1.0);", 4, [("Grown", grown, "")], x, y)


def ue2_decoration_program(mat, layered):
    """The texture of a decoration, what its vertices tell (ue2_decoration), its light, and its colour and alpha."""
    uv = ue2_base_uv(mat)
    tex, _ = ue2_texture(mat, uv, -700, 0, split=True)
    grown = ue2_decoration(mat, -1100, 1300)
    light = ue2_decoration_light(mat, grown, -900, 900)
    one = expr(mat, unreal.MaterialExpressionConstant, -900, 1700, r=1.0)
    program = ue2_program(mat, tex, light, ue2_detail(mat, uv, -900, -900), -800, 2500, alpha=one, unlit=scalar_param(mat, "UnlitSurface", 0.0, -900, 300)) if layered else tex
    return tex, grown, light, program


def build_ut2004_master(name, blend, two_sided, layered, decoration=False):
    """A UE2 material: one texture with UE2 modifiers, or with layered several (ue2_program), UE2 light (ue2_light) and fog,
    and the parameters the runtime content provider sets (Source/OpenUT2k4/ArenaRuntimeMaterials.cpp). blend: "opaque",
    "masked" (alpha up to "MaskRef" is cut out, like in "translucent" and "additive"), "translucent" (alpha blending; scalar
    "Premultiplied" 1: FB_AlphaModulate, 2: colour * alpha + light on top), "additive" (FB_Translucent; "Plain" 1:
    OB_Translucent; "Brighten" 1: FB_Brighten, adds colour * alpha; with layers also what is drawn in passes: "Under" 1: 2 * Behind * scene
    + colour, 2: (1 - Behind) * scene + colour), "modulate" (2 * texture * scene; "Darken" 1: scene * (1 - texture)).
    Two-sidedness cannot be changed on dynamic instances in cooked builds, hence the _2S variants.

    "Detail" is a detail texture (ue2_detail). Levels without baked light use "Base" alone with "Emissive", "EmissiveAlpha", "Roughness", "Specular" and UE5 lights;
    on baked levels UE2's "UnlitSurface" and "GlowAlpha" (full brightness where the texture's alpha is set) apply. "SeqLit" 1: the
    next item of a MaterialSequence is lit while it fades in (inside a Shader; UE2 does not light it on a bare surface).
    "ParticleColor": the colour of a mesh particle, 2 x is multiplied with the finished material, and its alpha.
    "WritesDepth" 1: a see-through material that covers what UE2 draws after it (ue2_covered).
    decoration: on what grows or lies on a terrain ("translucent": UE2 blends all of it, ue2_decoration); what it covers has a
    material of its own (build_decoration_cover)."""
    mat = get_or_create_material(name, UT2004_MATERIAL_DIR)
    modes = {"opaque": unreal.BlendMode.BLEND_OPAQUE, "masked": unreal.BlendMode.BLEND_MASKED,
             "translucent": unreal.BlendMode.BLEND_ALPHA_COMPOSITE, "additive": unreal.BlendMode.BLEND_TRANSLUCENT,
             "modulate": unreal.BlendMode.BLEND_MODULATE}
    lit = blend in ("opaque", "masked", "translucent") and not decoration
    mat.set_editor_property("blend_mode", modes[blend])
    if blend not in ("opaque", "masked"):
        before_dof(mat)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT if lit
                            else unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", two_sided)
    if blend == "masked":
        mat.set_editor_property("opacity_mask_clip_value", 0.5)
    elif blend != "opaque":
        # (into the custom depth all of it is drawn, however transparent, see ue2_covered; decorations have build_decoration_cover)
        mat.set_editor_property("allow_translucent_custom_depth_writes", not decoration)
        mat.set_editor_property("opacity_mask_clip_value", 0.0)
    set_usages(mat)

    uv = ue2_base_uv(mat)
    tex, following = ue2_texture(mat, uv, -700, 0, split=True)
    detail = ue2_detail(mat, uv, -900, -900)
    grown = ue2_decoration(mat, -1100, 1300) if decoration else None
    light = ue2_decoration_light(mat, grown, -900, 900) if decoration else ue2_light(mat, -900, 900)
    unlit = scalar_param(mat, "UnlitSurface", 0.0, -900, 300)
    vertex_alpha = expr(mat, unreal.MaterialExpressionConstant, -900, 1700, r=1.0) if decoration else ue2_vertex_alpha(mat, -900, 1700)
    program = tex
    if layered:
        full = custom(mat, "UE2 light or unlit", "return float4(lerp(Light.rgb, 1.0, UnlitSurface), Light.a);", 4,
                      [("Light", light, ""), ("UnlitSurface", unlit, "")], -800, 900)
        full_bright = custom(mat, "UE2 unlit", "return max(UnlitSurface, P0.x > 1.5 && P0.x < 2.5 ? 1.0 : 0.0);", 1,
                             [("UnlitSurface", unlit, ""), ("P0", ue2_data(mat, 0, -1100, 1800), "RGBA")], -900, 1800)
        program = ue2_program(mat, tex, full, detail, -800, 2500, alpha=vertex_alpha, unlit=full_bright,
                              behind=blend == "additive")
    else:
        # (the texture's own alpha, multiplied by the light's where there is light)
        program = custom(mat, "UE2 texture alpha", "return float4(T.rgb, T.a * lerp(VA, 1.0, saturate(UnlitSurface)));", 4,
                         [("T", tex, ""), ("VA", vertex_alpha, ""), ("UnlitSurface", unlit, "")], -800, 900)
    # (the colour of a decoration is that of the terrain below it)
    particle = ("ParticleColor", custom(mat, "UE2 terrain colour", "return float4(Ground, saturate((R.y - length(Grown.xyz) * R.w) / max(R.y - R.x, 0.01)));", 4, [
        ("Ground", expr(mat, unreal.MaterialExpressionVertexColor, -900, 2000), ""), ("Grown", grown, ""), ("R", ue2_data(mat, 2, -900, 2100), "RGBA")],
        -700, 2000), "") if decoration else ("ParticleColor", vec_param(mat, "ParticleColor", (0.5, 0.5, 0.5, 1.0), -700, 2000), "RGBA")
    pins = [("T", tex, ""), ("P", program, ""), ("Light", light, ""), ("UnlitSurface", unlit, ""),
            ("GlowAlpha", scalar_param(mat, "GlowAlpha", 0.0, -700, 420), ""), ("Fog", ue2_fog(mat, -700, 1900), ""), particle]
    # S: UE2's colour before fog and blending, Alpha: its alpha
    shade = UE2_GAMMA + "float Baked = Light.a;\nfloat Alpha = lerp(T.a, P.a, Baked) * ParticleColor.a;\nfloat3 S = " + (
        "P.rgb;\n" if layered else
        "saturate(2.0 * Detail * saturate((T.rgb - Next) * lerp(Light.rgb, 1.0, saturate(UnlitSurface + GlowAlpha * T.a)) + Next));\n")
    shade += "S = saturate(S * 2.0 * ParticleColor.rgb);\nT.rgb = saturate(T.rgb * 2.0 * ParticleColor.rgb);\n"
    if not layered:
        pins += [("Next", following, ""), ("Detail", detail, "")]
    if blend not in ("opaque", "masked"):
        pins += [("Covered", ue2_covered(mat, -700, 2400, grown=ue2_grown_pins(mat, grown, -1300, 2400) if decoration else None), ""), ("WritesDepth", scalar_param(mat, "WritesDepth", 0.0, -700, 2300), "")]
    # (the pass that draws the custom depth is the one without scene textures; what is clearly see-through leaves every second
    # pixel to what lies behind it, ue2_covered)
    not_covered = "clip(0.5 - Covered);\n" if decoration else """#if SCENE_TEXTURES_DISABLED
clip(WritesDepth - 0.5);
if (%s && ((uint(Parameters.SvPosition.x) + uint(Parameters.SvPosition.y)) & 1u) != 0u) clip(-1.0);
#endif
clip(0.5 - Covered);
""" % ("Alpha < 0.75" if blend == "translucent" else "true")
    if blend == "modulate":
        pins.append(("Darken", scalar_param(mat, "Darken", 0.0, -700, 300), ""))
        ue2_modulate_output(mat, shade + """S = lerp(T.rgb, S, Baked);
float Fade = 1.0 - Fog.a * Baked;
float3 F = Darken > 0.5 ? 1.0 - S * Fade : 2.0 * lerp(0.5, S, Fade);
float3 Classic = U.L(F);""", pins, custom(mat, "UE2 not covered", shade + not_covered + "return 0.5;", 1, pins, -300, 150))
        finish_material(mat)
        return

    pins += [("Emissive", scalar_param(mat, "Emissive", 0.0, -700, 350), ""), ("EmissiveAlpha", scalar_param(mat, "EmissiveAlpha", 0.0, -700, 450), "")]
    shade += "float Glow = Emissive + EmissiveAlpha * T.a;\n"
    if lit:
        # (a see-through one is blended with what its shader gives, already multiplied by the opacity)
        base = custom(mat, "UE2 base colour", UE2_GAMMA + "return U.L(saturate(T.rgb * (Baked > 0.5 ? 1.0 : 4.0 * Detail * ParticleColor.rgb)))"
                      + (" * (Baked > 0.5 ? 1.0 : saturate(T.a * Opacity));" if blend == "translucent" else ";"), 3,
                      [("T", tex, ""), ("Detail", detail, ""), ("Baked", ue2_global(mat, "Baked", -700, -200), ""), particle]
                      + ([("Opacity", scalar_param(mat, "Opacity", 1.0, -700, 550), "")] if blend == "translucent" else []), -300, -300)
        to_prop(base, unreal.MaterialProperty.MP_BASE_COLOR)
        roughness = scalar_param(mat, "Roughness", 0.8, -700, 150)
        if blend == "translucent":
            to_prop(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
        else:
            # A moving projector that UE2 multiplies with the texture of a BSP surface takes the colour at UV 0, 0 for all of
            # it. On baked levels nothing uses metallic, roughness and ambient occlusion: they carry it (build_projector_material).
            # Of other surfaces the first one tells when they are drawn (ue2_covered); sections of a mesh that come after a
            # see-through one cover that, too (custom primitive data 7: + 0.25 if all solid ones do, else AfterThrough of theirs).
            corner = texture_param(mat, "Base", -900, -500, expr(mat, unreal.MaterialExpressionConstant2Vector, -1100, -500, r=0.0, g=0.0),
                                   expr(mat, unreal.MaterialExpressionConstant, -1100, -400, r=0.0))
            carried = custom(mat, "UE2 texture corner", UE2_GAMMA + """float Bsp = %s == 1u ? Light.a : 0.0;
const uint Order = %s;
return lerp(float3(Order > 0u ? (Order + (max(frac(P1.w), AfterThrough) > 0.1 ? 1.0 : 0.0)) / 255.0 * Light.a : 0.0, Roughness, 1.0), U.T(Corner, SRGB, 1u), Bsp);""" % (ue2_kind("P1"), ue2_order("P1")), 3,
                             [("Corner", corner, "RGB"), ("Roughness", roughness, ""), ("P1", ue2_data(mat, 1, -900, 150), "RGBA"),
                              ("AfterThrough", scalar_param(mat, "AfterThrough", 0.0, -900, 250), ""),
                              ("Light", light, ""), ue2_srgb(mat, -900, -200)], -500, 100)
            for channel, prop in (("r", unreal.MaterialProperty.MP_METALLIC), ("g", unreal.MaterialProperty.MP_ROUGHNESS),
                                  ("b", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)):
                to_prop(mask(mat, carried, channel, -300, 150), prop)
        # On baked levels the specular level, which nothing uses there, tells projectors and lights (build_projector_material)
        # what kind of surface it is: custom primitive data 7 = 0 anything that moves, 1 BSP, 2 static mesh, 3 terrain,
        # 4 takes no projectors, 5 the sky box, 8 a picture of its own (EArenaSurfaceKind); + 8 for unlit surfaces.
        spec = custom(mat, "UE2 surface kind", """float Unlit = max(UnlitSurface, P0.x > 1.5 && P0.x < 2.5 ? 1.0 : 0.0);
return lerp(Specular, %s, Light.a);""" % ue2_store_kind("float%s + 8.0 * Unlit" % ue2_kind("P1")), 1,
                      [("Specular", scalar_param(mat, "Specular", 0.3, -700, 250), ""), ("UnlitSurface", unlit, ""),
                       ("P0", ue2_data(mat, 0, -700, 700), "RGBA"), ("P1", ue2_data(mat, 1, -700, 800), "RGBA"), ("Light", light, "")], -300, 250)
        to_prop(spec, unreal.MaterialProperty.MP_SPECULAR)
    if blend in ("opaque", "masked"):
        # (projectors read it, build_projector_material)
        mat.set_editor_property("tangent_space_normal", False)
        normal = expr(mat, unreal.MaterialExpressionVertexInterpolator, -700, 2600)
        link(ue2_normal(mat, -900, 2600), normal)
        to_prop(custom(mat, "UE2 surface normal", "return normalize(N) * Side;", 3,
                       [("N", normal, ""), ("Side", expr(mat, unreal.MaterialExpressionTwoSidedSign, -700, 2700), "")], -300, 700), unreal.MaterialProperty.MP_NORMAL)
        pins.append(("P1", ue2_data(mat, 1, -700, 2100), "RGBA"))
        out = custom(mat, "UE2 shade", shade + """// (8: for a picture of its own, linear and without fog)
return lerp(U.L(T.rgb) * Glow, """ + ue2_kind("P1") + """ == 8u ? U.L(S) : lerp(S, Fog.rgb, Fog.a), Baked);""", 3, pins, -300, 400)
        to_prop(out, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        if blend == "masked":
            alpha = custom(mat, "UE2 alpha test", "return %s ? 0.0 : lerp(T.a, P.a - MaskRef + 0.5, Light.a) * Opacity;" % UE2_TOO_NEAR, 1,
                           [("T", tex, ""), ("P", program, ""), ("Light", light, ""), ("MaskRef", scalar_param(mat, "MaskRef", 0.5, -700, 600), ""),
                            ("Opacity", scalar_param(mat, "Opacity", 1.0, -700, 550), "")], -300, 600)
            to_prop(alpha, unreal.MaterialProperty.MP_OPACITY_MASK)
    elif blend == "translucent":
        pins += [("Opacity", scalar_param(mat, "Opacity", 1.0, -700, 550), ""),
                 ("Premultiplied", scalar_param(mat, "Premultiplied", 0.0, -700, 650), ""),
                 ("MaskRef", scalar_param(mat, "MaskRef", 0.0, -700, 600), "")]
        out = custom(mat, "UE2 shade", shade + not_covered + """float a = saturate(Alpha * Opacity);
clip(Baked > 0.5 && MaskRef > 0.0 ? Alpha - MaskRef : 1.0);
// (the scene becomes this + scene * (1 - a). The target ends at 1 and so does what is blended into it: what isn't multiplied by its alpha
// can't be made up for by a division)
S = Premultiplied > 1.5 ? S * (1.0 - Fog.a) + Fog.rgb * (Fog.a * a) : Premultiplied > 0.5 ? S * (1.0 - Fog.a) : lerp(S, Fog.rgb, Fog.a) * a;
float Seen = saturate(T.a * Opacity);
""" + ("return float4(Level > 0.5 ? S : U.L(S / max(a, 0.001)) * a, a);" if decoration else
       "return lerp(float4(U.L(T.rgb) * Glow * Seen, Seen), float4(S, a), Baked);"), 4,
                     pins + ([("Level", ue2_global(mat, "Baked", -700, 1000), "")] if decoration else []), -300, 400)
        to_prop(mask(mat, out, "rgb", -100, 400), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        to_prop(mask(mat, out, "a", -100, 550), unreal.MaterialProperty.MP_OPACITY)
    else:
        pins += [("Intensity", scalar_param(mat, "Intensity", 1.0, -700, 550), ""), ("Plain", scalar_param(mat, "Plain", 0.0, -700, 600), ""),
                 ("Brighten", scalar_param(mat, "Brighten", 0.0, -700, 650), ""),
                 ("MaskRef", scalar_param(mat, "MaskRef", 0.0, -700, 600), "")]
        opacity = custom(mat, "UE2 alpha test", shade + not_covered + "clip(Baked > 0.5 && MaskRef > 0.0 ? Alpha - MaskRef : 1.0);\nreturn 0.5;", 1, pins, -300, 150)
        ue2_dual_output(mat, shade + """S *= lerp(1.0, Alpha, Brighten) * saturate(Intensity) * (1.0 - Fog.a);
float3 Add = lerp(U.L(T.rgb) * Intensity * lerp(1.0, T.a, Brighten), S, Baked);
float3 Mul = max(Brighten, Plain) > 0.5 ? 1.0 : 1.0 - S * Baked;""" + ("""
if (Under > 0.5)
{
	float3 F = lerp(T.rgb, saturate(Behind * 2.0 * ParticleColor.rgb), Baked);
	float Fade = 1.0 - Fog.a * Baked;
	F = Under > 1.5 ? 1.0 - F * Fade : 2.0 * lerp(0.5, F, Fade);
	Mul = lerp(U.L(F), min(F, 1.0), Baked);
	// (what an earlier pass and the scene add up to ends at 1 before this one multiplies it; for more than 1 see ue2_modulate_output)
	float3 End = lerp(Limit, 1.0, Fog.a);
	Add = (select(End < 1.0, min(S, max(End - Scene * F, 0.0)), S) + max(F - 1.0, 0.0) * Scene) * Baked;
}""" if layered else ""), pins + ([("Behind", program, "Behind"), ("Limit", program, "Limit"), ("Under", scalar_param(mat, "Under", 0.0, -700, 850), ""),
                                                                ("Scene", scene_color(mat, -700, 750), "")] if layered else []), opacity)
    finish_material(mat)


UE2_TERRAIN_LAYERS = 20


def build_terrain_master():
    """UE2 terrain (Source/OpenUT2k4/ArenaTerrain.*): the textures "Layer0" to "Layer19" cover each other in this order, by
    their alpha maps, four in each of "Weights0" to "Weights4" (r, g, b, a; "WeightMap" = scale and offset from the world
    position to its coordinates); the first one is solid. "LayerU<i>", "LayerV<i>" make the texture coordinates from the world
    position in centimetres. Every layer is lit by itself, like in UE2. "LayerCount": how many there are; "LayerSRGB": bit i is
    set if layer i is an sRGB texture and not plain UE2 bytes."""
    mat = get_or_create_material("M_ImportedTerrain", UT2004_MATERIAL_DIR)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    light = ue2_light(mat, -900, 900)
    pix = expr(mat, unreal.MaterialExpressionWorldPosition, -2000, 0,
               world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS)
    pins = [("P", local_position(mat, pix, -1700, 0), ""), ("Light", light, ""),
            ("WeightMap", vec_param(mat, "WeightMap", (0.0, 0.0, 0.0, 0.0), -1700, 200), "RGBA"),
            ("Count", scalar_param(mat, "LayerCount", 1.0, -1700, 400), ""), ("LayerSRGB", scalar_param(mat, "LayerSRGB", 0.0, -1700, 500), "")]
    # from the top down, so that covered layers are not even sampled
    code = UE2_GAMMA + """float2 At = P.xy * WeightMap.xy + WeightMap.zw;
const float3 Px = DDX(P), Py = DDY(P);
const uint Srgb = uint(LayerSRGB + 0.5);
float Left = 1.0;
float3 Own = 0.0;
Lit = 0.0;
"""
    for i in reversed(range(UE2_TERRAIN_LAYERS)):
        y = -3000 + 300 * i
        pins += [("T%d" % i, texture_object(mat, "Layer%d" % i, -1300, y), ""),
                 ("Ru%d" % i, vec_param(mat, "LayerU%d" % i, (0.001, 0.0, 0.0, 0.0), -1000, y), "RGBA"),
                 ("Rv%d" % i, vec_param(mat, "LayerV%d" % i, (0.0, 0.001, 0.0, 0.0), -800, y), "RGBA")]
        if i % 4 == 3:
            k = i // 4
            pins.append(("W%d" % k, texture_object(mat, "Weights%d" % k, -1300, y + 150), ""))
            code += """float4 w%d = 0.0;
BRANCH
if (Count > %d.5 && Left > 0.002)
	w%d = Texture2DSampleLevel(W%d, View.MaterialTextureBilinearClampedSampler, At, 0);
""" % (k, max(i - 3, 0), k, k)
        weight = "w%d.%s" % (i // 4, "xyzw"[i % 4]) if i else "1.0"
        code += """BRANCH
if (Count > %d.5 && Left * %s > 0.002)
{
	float3 c = Texture2DSampleGrad(T%d, View.MaterialTextureBilinearWrapedSampler, float2(dot(Ru%d.xyz, P) + Ru%d.w, dot(Rv%d.xyz, P) + Rv%d.w),
		float2(dot(Ru%d.xyz, Px), dot(Rv%d.xyz, Px)), float2(dot(Ru%d.xyz, Py), dot(Rv%d.xyz, Py))).rgb;
	c = (Srgb >> %du & 1u) != 0u ? U.G(c) : c;
	Own += c * (Left * %s);
	Lit += saturate(c * Light.rgb) * (Left * %s);
	Left *= 1.0 - %s;
}
""" % ((i, weight) + (i,) * 10 + (weight,) * 3) if i else """{
	float3 c = Texture2DSampleGrad(T0, View.MaterialTextureBilinearWrapedSampler, float2(dot(Ru0.xyz, P) + Ru0.w, dot(Rv0.xyz, P) + Rv0.w),
		float2(dot(Ru0.xyz, Px), dot(Rv0.xyz, Px)), float2(dot(Ru0.xyz, Py), dot(Rv0.xyz, Py))).rgb;
	c = (Srgb & 1u) != 0u ? U.G(c) : c;
	Own += c * Left;
	Lit += saturate(c * Light.rgb) * Left;
}
"""
    layers = custom(mat, "UE2 terrain layers", code + "return Own;", 3, pins, -400, 0)
    lit = unreal.CustomOutput()
    lit.set_editor_property("output_name", "Lit")
    lit.set_editor_property("output_type", unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    layers.set_editor_property("additional_outputs", [lit])
    to_prop(custom(mat, "UE2 base colour", UE2_GAMMA + "return U.L(Own);", 3, [("Own", layers, "return")], -100, -200), unreal.MaterialProperty.MP_BASE_COLOR)
    to_prop(expr(mat, unreal.MaterialExpressionConstant, -100, -50, r=0.8), unreal.MaterialProperty.MP_ROUGHNESS)
    to_prop(custom(mat, "UE2 surface kind", "return lerp(0.3, %s, Light.a);" % ue2_store_kind("float" + ue2_kind("P1")), 1,
                   [("P1", ue2_data(mat, 1, -400, 300), "RGBA"), ("Light", light, "")], -100, 100), unreal.MaterialProperty.MP_SPECULAR)
    to_prop(custom(mat, "UE2 shade", "return lerp(Lit, Fog.rgb, Fog.a) * Light.a;", 3,
                   [("Lit", layers, "Lit"), ("Light", light, ""), ("Fog", ue2_fog(mat, -400, 1900), "")], -100, 250),
            unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish_material(mat)


def build_ut2004_masters():
    if not EAL.does_directory_exist(UT2004_MATERIAL_DIR):
        EAL.make_directory(UT2004_MATERIAL_DIR)
    build_terrain_master()
    for blend in ("opaque", "masked", "translucent", "additive", "modulate"):
        for layered in (False, True):
            name = "M_Imported" + blend.capitalize() + ("Layers" if layered else "")
            build_ut2004_master(name, blend, False, layered)
            build_ut2004_master(name + "_2S", blend, True, layered)


def build_decoration_masters():
    if not EAL.does_directory_exist(UT2004_MATERIAL_DIR):
        EAL.make_directory(UT2004_MATERIAL_DIR)
    for layers in ("", "Layers"):
        build_ut2004_master("M_ImportedDecoration" + layers, "translucent", True, bool(layers), decoration=True)
        build_decoration_cover("M_ImportedDecorationCover" + layers, bool(layers))


# Where a projector's rays meet the scene, in the space of the mesh that encloses its volume. Pix / PixDepth: this pixel of
# that mesh, camera relative.
def projected_position(mat, x, y):
    pix = expr(mat, unreal.MaterialExpressionWorldPosition, x - 400, y,
               world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS)
    pos = custom(mat, "Scene position", "return Pix * (Depth / max(PixDepth, 1.0));", 3,
                 [("Pix", pix, ""), ("Depth", expr(mat, unreal.MaterialExpressionSceneDepth, x - 400, y + 100), ""),
                  ("PixDepth", expr(mat, unreal.MaterialExpressionPixelDepth, x - 400, y + 200), "")], x - 200, y)
    return local_position(mat, pos, x, y)


def local_position(mat, pos, x, y):
    local = expr(mat, unreal.MaterialExpressionTransformPosition, x, y,
                 transform_source_type=unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_TRANSLATED_WORLD,
                 transform_type=unreal.MaterialPositionTransformSource.TRANSFORMPOSSOURCE_LOCAL)
    link(pos, local)
    return local


def scene_texture(mat, which, x, y):
    return expr(mat, unreal.MaterialExpressionSceneTexture, x, y, scene_texture_id=which)


def projector_direction(mat, x, y, axis=(1, 0, 0)):
    """An axis of a projector's component in the world: x is the direction it shines in, y its right, z its up."""
    out = expr(mat, unreal.MaterialExpressionTransform, x, y,
               transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_LOCAL,
               transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_WORLD)
    link(expr(mat, unreal.MaterialExpressionConstant3Vector, x - 200, y, constant=unreal.LinearColor(*axis, 0)), out)
    return out


def projector_axes(mat, size, x, y):
    """What UE2_FACING needs of a projector: size is its "ProjSize"."""
    return [("Dir", projector_direction(mat, x, y), ""), ("Right", projector_direction(mat, x, y + 60, (0, 1, 0)), ""),
            ("Up", projector_direction(mat, x, y + 120, (0, 0, 1)), ""), ("Frustum", size, "RGBA")]


def projector_gradient(mat, pos, span, x, y):
    """The alpha of a projector's GradientTexture. It runs along the projection, without the first and the last of its 64
    rows; only the first of its 8 columns is filled."""
    along = custom(mat, "Gradient UV", "return float3(0.0625, clamp(0.0147 + 0.9675 * Pos.x / Range.x, 0.0078, 0.9922), 0.0);", 3,
                   [("Pos", pos, ""), ("Range", span, "RGBA")], x - 400, y)
    return texture_param(mat, "Gradient", x, y, mask(mat, along, "rg", x - 200, y), expr(mat, unreal.MaterialExpressionConstant, x - 200, y + 100, r=0.0))


# How much a surface that faces the projector gets, "Facing" (1 with bProjectOnBackfaces): the cosine. Where bLookedUp (what
# moves, and under a projector that moves meshes and terrain, too) UE2 looks a vector up in a cube map of unit vectors that also
# depends on where the camera looks: the normal + the camera's direction in the projector's texture space, which leans the
# more the wider the projector opens. (Measured from 48 directions: within 0.02, seen from its left 0.03.)
# UE2_FACING_NARROW: for a projector that hardly opens.
UE2_FACING = """float3 N = normalize(Normal), D = normalize(Dir);
float Facing = -dot(N, D);
if (Backfaces > 0.5) Facing = bMesh || Facing > 0.0 ? 1.0 : 0.0;
else if (bLookedUp && Facing > 0.0)
{
	float3 V = N + ResolvedView.ViewForward;
	float Along = dot(V, D);
	float2 Off = float2(dot(V, normalize(Right)) + Frustum.z * Along, dot(V, normalize(Up)) - Frustum.z * Along);
	Facing /= sqrt(max(Facing * Facing + dot(Off, Off), 1e-6));
}
Facing = saturate(Facing);
"""
UE2_FACING_NARROW = UE2_FACING.replace("""	float2 Off = float2(dot(V, normalize(Right)) + Frustum.z * Along, dot(V, normalize(Up)) - Frustum.z * Along);
""", "").replace("dot(Off, Off)", "dot(V, V) - Along * Along")

# What the fading along the projection leaves: "ProjRange".z is 0 for none, 1 linear, 2 by the alpha of "Gradient" ("Grad"), 3 by
# it where UE2 looks the strength up, else linear.
UE2_FADED = "(Range.z < 0.5 ? 1.0 : Range.z < 1.5 || (Range.z > 2.5 && !bLookedUp) ? saturate(1.0 - Pos.x / Range.x) : Grad)"

# Whether the surface at the pixel takes the projector ("Takes"; kinds of surfaces: see build_ut2004_master)
UE2_RECEIVES = """float Code = %s;
if (Code < 0.0 || Code > 15.0) Code = 0.0;
bool bUnlit = Code >= 8.0;
if (bUnlit) Code -= 8.0;
bool bMesh = Code < 0.5 || Code == 2.0 || Code == 6.0, bLookedUp = bMesh || Code == 3.0;
float Takes = Code < 0.5 ? Receivers.r : Code == 1.0 ? Receivers.g : Code == 2.0 || Code == 6.0 ? Receivers.b : Code == 3.0 ? Receivers.a : 0.0;
if (bUnlit && !bMesh && OnUnlit < 0.5) Takes = 0.0;
""" % ue2_stored_kind("Spec.r") + UE2_FACING + "Takes *= Facing;\n"


def projector_receiver(mat, size, x, y):
    return projector_axes(mat, size, x - 400, y + 300) + [
            ("Spec", scene_texture(mat, unreal.SceneTextureId.PPI_STORED_SPECULAR, x - 600, y), ""),
            ("Normal", mask(mat, scene_texture(mat, unreal.SceneTextureId.PPI_WORLD_NORMAL, x - 600, y + 200), "rgb", x - 400, y + 200), ""),
            ("Receivers", vec_param(mat, "Receivers", (1.0, 1.0, 1.0, 1.0), x - 600, y + 400), "RGBA"),
            ("Backfaces", scalar_param(mat, "Backfaces", 0.0, x - 600, y + 600), ""),
            ("OnUnlit", scalar_param(mat, "OnUnlit", 0.0, x - 600, y + 700), "")]


def build_projector_material(name, blend, geometry, layered=False, marks=False):
    """A UE2 Projector (Source/OpenUT2k4/ArenaProjectors.*). geometry: drawn on a copy of the level's surfaces it hits, in the
    projector's own space (x along the projection, centimetres); UV 0 = how much the surface gets, 1: calculate that from the
    normal (-1: UE2 looks it up as well, but it gets all), UV 1 = (1 for terrain, which UE2 takes for white; 1 for a surface that blends and so is not in the depth buffer,
    but has a place in the drawing order).
    marks: the same for many projectors at once (UArenaMarksComponent). The triangles are in the world, with the direction of
    their projector as the colour (-1..1 as 0..1). UV 0 = how much the surface gets, when the mark came (real time); UV 1 = 1 for terrain
    + 2 for a surface that blends + 4 to calculate how much it gets, how much of the mark comes per second; UV 2 = y, z and
    UV 3 x in the projector's space, when the mark ends (game time; it fades out during the last second).
    Else on what is in the depth buffer inside a box: a cube of
    half size 1 with the projector's rotation, scaled; "BoxExtent", "BoxCentre" place it in the projector's space.

    "ProjSize" = (half width, half height at the projector, their growth per centimetre); "ProjRange" = (length, texels per
    centimetre at the projector, fading along the projection: see UE2_FADED; 1: only within the texture's square and the length); "ProjShift" = what is added to u, v. "MaterialOp": how the texture is combined with the
    surface's own: 0 it is not, 1 modulate, 2 alpha blend, 3 add, which UE2 shows as the texture alone. blend: how the result
    goes into the picture. All measured in UT2004."""
    mat = get_or_create_material(name, UT2004_MATERIAL_DIR)
    mat.set_editor_property("blend_mode", {"modulate": unreal.BlendMode.BLEND_MODULATE, "add": unreal.BlendMode.BLEND_ADDITIVE,
                                           "alpha": unreal.BlendMode.BLEND_TRANSLUCENT}[blend])
    before_dof(mat)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("disable_depth_test", not geometry)
    mat.set_editor_property("two_sided", geometry)
    if not marks:  # (a component of its own draws them)
        set_usages(mat)
    size = vec_param(mat, "ProjSize", (100.0, 100.0, 0.0, 0.0), -3000, 300)
    span = vec_param(mat, "ProjRange", (1000.0, 1.0, 0.0, 0.0), -3000, 500)
    scene_depth = expr(mat, unreal.MaterialExpressionSceneDepth, -3000, 700)
    if geometry:
        pix = expr(mat, unreal.MaterialExpressionWorldPosition, -3400, 0,
                   world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS)
        def coords(index):
            return expr(mat, unreal.MaterialExpressionTextureCoordinate, -3400, 200 + 100 * index, coordinate_index=index)
        pos = custom(mat, "Projector space", "return float3(X.x, YZ);", 3, [("YZ", coords(2), ""), ("X", coords(3), "")], -3000, 0) if marks \
            else local_position(mat, pix, -3000, 0)
        # (towards the camera along the view ray: the picture stays the same, the depth test passes)
        to_prop(custom(mat, "Towards the camera", "return Pos * -0.002;", 3, [("Pos", pix, "")], -300, 700),
                unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    else:
        pix = None
        box = projected_position(mat, -3400, 0)
        pos = custom(mat, "Projector space", "return Pos * Extent.xyz + Centre.xyz;", 3,
                     [("Pos", box, ""), ("Extent", vec_param(mat, "BoxExtent", (1.0, 1.0, 1.0, 0.0), -3400, 300), ""),
                      ("Centre", vec_param(mat, "BoxCentre", (0.0, 0.0, 0.0, 0.0), -3400, 500), "")], -3000, 0)
    # u, v: 0..1 over the texture; z: 1 inside the projector; w: mip level (pixel size over texel size on the surface)
    proj = custom(mat, "Project", """float2 Half = max(Size.xy + Size.zw * max(Pos.x, 0.0), 0.01);
float2 UV = float2(0.5, 0.5) + float2(Pos.y, -Pos.z) * 0.5 / Half + Shift.xy;
float Inside = Range.w < 0.5 || (Pos.x >= 0.0 && Pos.x <= Range.x && all(UV >= 0.0) && all(UV <= 1.0)) ? 1.0 : 0.0;
float Pixel = Depth * ResolvedView.ClipToView[0][0] * 2.0 * ResolvedView.ViewSizeAndInvSize.z;
return float4(UV, Inside, log2(max(Pixel * Range.y * Size.x / Half.x, 1.0)));""", 4,
                  [("Pos", pos, ""), ("Size", size, "RGBA"), ("Range", span, "RGBA"), ("Depth", scene_depth, ""),
                   ("Shift", vec_param(mat, "ProjShift", (0.0, 0.0, 0.0, 0.0), -3000, 600), "")], -2700, 0)
    flat = mask(mat, proj, "rg", -2400, 0)
    tex = ue2_texture(mat, ue2_uv(mat, flat), -700, 0, None if geometry else mask(mat, proj, "a", -2400, 200))
    if layered:
        ones = expr(mat, unreal.MaterialExpressionConstant4Vector, -1000, 2300, constant=unreal.LinearColor(1, 1, 1, 1))
        half = expr(mat, unreal.MaterialExpressionConstant3Vector, -1000, 2400, constant=unreal.LinearColor(0.5, 0.5, 0.5, 0))
        tex = ue2_program(mat, tex, ones, half, -800, 2500, flat)
    pins = [("T", tex, ""), ("P", proj, ""), ("Pos", pos, ""), ("Grad", projector_gradient(mat, pos, span, -2300, 900), "A"), ("Range", span, "RGBA"),
            ("MaterialOp", scalar_param(mat, "MaterialOp", 0.0, -700, 500), ""),
            ("Surface", scene_texture(mat, unreal.SceneTextureId.PPI_STORED_BASE_COLOR, -700, 600), ""),
            ("Fog", ue2_fog(mat, -700, 1700, not geometry), "")]
    if geometry:
        pins += [("UV0", expr(mat, unreal.MaterialExpressionTextureCoordinate, -1000, 1100), ""),
                 ("UV1", expr(mat, unreal.MaterialExpressionTextureCoordinate, -1000, 1200, coordinate_index=1), ""),
                 ("Normal", expr(mat, unreal.MaterialExpressionVertexNormalWS, -1000, 1300), ""),
                 ("Pix", pix, ""), ("Depth", scene_depth, ""), ("Covered", ue2_covered(mat, -700, 2700), "")]
        pins += [("Dir", custom(mat, "Its direction", "return normalize(C * 2.0 - 1.0);", 3,
                                [("C", expr(mat, unreal.MaterialExpressionVertexColor, -1200, 1400), "")], -1000, 1400), "")] if marks \
            else projector_axes(mat, size, -1000, 1400)
        code = """bool bMesh = true, bLookedUp = true;
float Backfaces = 0.0;
""" + (UE2_FACING_NARROW if marks else UE2_FACING) + ("""uint Flags = uint(UV1.x + 0.5);
float2 Got = float2(UV0.x, (Flags >> 2) & 1u), White = float2(Flags & 1u, (Flags >> 1) & 1u);
""" if marks else "float2 Got = UV0, White = UV1;\n") + """float Takes = Got.y > 0.5 ? Facing : saturate(Got.x);
bLookedUp = abs(Got.y) > 0.5;
// only where this surface is what the picture shows (not what stands in front of it or shows through its holes)
float Own = dot(Pix, ResolvedView.ViewForward);
if (White.y < 0.5 ? abs(Depth - Own) > 0.5 + 0.001 * Own : Covered > 0.5) Takes = 0.0;
float3 M = White.x > 0.5 ? 1.0 : U.G(Surface.rgb);
float Op = MaterialOp;
"""
        if marks:
            pins.append(("UV3", coords(3), ""))
            code += "Takes *= saturate((ResolvedView.RealTime - UV0.y) * UV1.y) * saturate(UV3.y - ResolvedView.GameTime);\n"
    else:
        pins += projector_receiver(mat, size, -700, 900) + [("Box", box, "")]
        pins += [("Corner" + c, scene_texture(mat, which, -700, 1500), "") for c, which in (
            ("R", unreal.SceneTextureId.PPI_METALLIC), ("G", unreal.SceneTextureId.PPI_ROUGHNESS), ("B", unreal.SceneTextureId.PPI_MATERIAL_AO))]
        # (a projector that moves: of a BSP surface it has the texture's corner, terrain gets its texture as it is)
        code = UE2_RECEIVES + """if (any(abs(Box) > 1.0)) Takes = 0.0;
float3 M = Code == 1.0 ? float3(CornerR.r, CornerG.r, CornerB.r) : U.G(Surface.rgb);
float Op = Code == 3.0 ? 0.0 : MaterialOp;
"""
    code = UE2_GAMMA + code + """float Alpha = T.a;
float3 S = T.rgb;
if (Op > 1.5 && Op < 2.5) S = lerp(M, S, Alpha);
else if (Op > 0.5 && Op < 1.5) S = saturate(2.0 * M * S);
if (Op > 0.5) Alpha = 1.0;
Takes *= P.z * """ + UE2_FADED + ";\n"
    if blend == "modulate":
        ue2_modulate_output(mat, code + "float3 F = 2.0 * lerp(0.5, S, Takes * (1.0 - Fog.a)), Classic = F;\nfloat Baked = 1.0;", pins)
    elif blend == "add":
        out = custom(mat, "UE2 project", code + "return S * Takes * (1.0 - Fog.a);", 3, pins, -300, 0)
        to_prop(out, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    else:
        out = custom(mat, "UE2 project", code + "return float4(lerp(S, Fog.rgb, Fog.a), saturate(Takes * Alpha));", 4, pins, -300, 0)
        to_prop(mask(mat, out, "rgb", -100, 0), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        to_prop(mask(mat, out, "a", -100, 150), unreal.MaterialProperty.MP_OPACITY)
    finish_material(mat)


def build_projector_materials():
    for blend in ("modulate", "add", "alpha"):
        for layered in (False, True):
            build_projector_material("M_ArenaProjector" + blend.capitalize() + ("Layers" if layered else ""), blend, False, layered)
            build_projector_material("M_ArenaProjected" + blend.capitalize() + ("Layers" if layered else ""), blend, True, layered)
            build_projector_material("M_ArenaMark" + blend.capitalize() + ("Layers" if layered else ""), blend, True, layered, True)
    build_pawn_shadow_material()
    build_dynamic_light_material()
    build_ue2_picture_material()


def build_pawn_shadow_material():
    """UE2's ShadowProjector (Source/OpenUT2k4/ArenaProjectors.*): what is in the depth buffer inside a box around it gets the
    shadow of a player or vehicle, black, fading out along the projection. "Shape": the actor as the light sees it,
    white on black (FArenaSilhouette draws it). The other parameters like build_projector_material's."""
    mat = get_or_create_material("M_ArenaPawnShadow", UT2004_MATERIAL_DIR)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MODULATE)
    before_dof(mat)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("disable_depth_test", True)
    set_usages(mat)
    box = projected_position(mat, -3400, 0)
    pos = custom(mat, "Projector space", "return Pos * Extent.xyz + Centre.xyz;", 3,
                 [("Pos", box, ""), ("Extent", vec_param(mat, "BoxExtent", (1.0, 1.0, 1.0, 0.0), -3400, 300), ""),
                  ("Centre", vec_param(mat, "BoxCentre", (0.0, 0.0, 0.0, 0.0), -3400, 500), "")], -3000, 0)
    size = vec_param(mat, "ProjSize", (100.0, 100.0, 0.0, 0.0), -3000, 300)
    span = vec_param(mat, "ProjRange", (1000.0, 1.0, 0.0, 0.0), -3000, 500)
    # u, v: 0..1 over the texture; z: 1 inside the projector
    proj = custom(mat, "Project", """float2 Half = max(Size.xy + Size.zw * max(Pos.x, 0.0), 0.01);
float2 UV = float2(0.5, 0.5) + float2(Pos.y, -Pos.z) * 0.5 / Half;
float Inside = Pos.x >= 0.0 && all(UV >= 0.0) && all(UV <= 1.0) && all(abs(Box) <= 1.0) ? 1.0 : 0.0;
return float3(UV, Inside);""", 3, [("Pos", pos, ""), ("Size", size, "RGBA"), ("Box", box, "")], -2700, 0)
    shape = texture_param(mat, "Shape", -2300, 0, mask(mat, proj, "rg", -2500, 0), expr(mat, unreal.MaterialExpressionConstant, -2500, 200, r=0.0))
    pins = [("P", proj, ""), ("Shape", shape, "R"), ("Darkness", scalar_param(mat, "Darkness", 1.0, -700, 500), ""),
            ("Pos", pos, ""), ("Range", span, "RGBA"), ("Grad", projector_gradient(mat, pos, span, -2300, 900), "A"),
            ("Fog", ue2_fog(mat, -700, 1700, True), "")]
    pins += projector_receiver(mat, size, -700, 900)
    code = UE2_RECEIVES + "return 1.0 - Shape * P.z * " + UE2_FADED + " * Takes * Darkness * (1.0 - Fog.a);"
    to_prop(custom(mat, "UE2 shadow", code, 3, pins, -300, 0), unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    finish_material(mat)


def build_dynamic_light_material():
    """A UE2 light that moves or appears during the game (rocket, flag, explosion), on the level's BSP: drawn on the inside of a
    unit sphere scaled to the light's radius. "LightColor": its colour * brightness (1 = 255); "Quadratic" 1:
    LE_QuadraticNonIncidence.

    UE2 draws the lit surfaces again: S + scene * (1 - S), S = the texture without its detail texture * a light spot whose
    brightness falls off linearly along the surface (measured in UT2004; spotlights have none). It does not matter which side
    of a surface the light is on, so that it also shines through walls. Meshes and terrain are lit per vertex (ue2_light)."""
    mat = get_or_create_material("M_ArenaDynamicLight", UT2004_MATERIAL_DIR)
    mat.set_editor_property("disable_depth_test", True)
    set_usages(mat)
    pins = [("Pos", projected_position(mat, -1500, 0), ""), ("LightColor", vec_param(mat, "LightColor", (1.0, 1.0, 1.0, 1.0), -700, 300), ""),
            ("Quadratic", scalar_param(mat, "Quadratic", 0.0, -700, 500), ""),
            ("Surface", scene_texture(mat, unreal.SceneTextureId.PPI_STORED_BASE_COLOR, -700, 600), ""),
            ("Fog", ue2_fog(mat, -700, 1700, True), ""),
            ("Spec", scene_texture(mat, unreal.SceneTextureId.PPI_STORED_SPECULAR, -1300, 900), "")]
    normal = expr(mat, unreal.MaterialExpressionTransform, -900, 1100,
                  transform_source_type=unreal.MaterialVectorCoordTransformSource.TRANSFORMSOURCE_WORLD,
                  transform_type=unreal.MaterialVectorCoordTransform.TRANSFORM_LOCAL)
    link(mask(mat, scene_texture(mat, unreal.SceneTextureId.PPI_WORLD_NORMAL, -1300, 1100), "rgb", -1100, 1100), normal)
    pins.append(("Normal", normal, ""))
    ue2_dual_output(mat, UE2_GAMMA + """float Kind = %s;
float3 N = normalize(Normal);
float Height = -dot(N, Pos);
float Light = 0.0;
if (Kind == 1.0 && dot(Pos, Pos) < 1.0)
{
	float Edge = sqrt(max(1.0 - Height * Height, 1e-4));
	Light = (Quadratic > 0.5 ? 1.575 * Edge : 3.17 * sqrt(1.0 - abs(Height))) * max(1.0 - length(Pos + N * Height) / (0.952 * Edge), 0.0);
}
float3 Add = saturate(U.G(Surface.rgb) * LightColor.rgb * Light) * (1.0 - Fog.a);
float3 Mul = 1.0 - Add;""" % ue2_stored_kind("Spec.r"), pins)
    finish_material(mat)


# =============================================================================
# Maps
# =============================================================================

def build_map(name, game_mode_path):
    path = "%s/%s" % (MAPS_DIR, name)
    les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
    if EAL.does_asset_exist(path):
        if not les.load_level(path):
            error("could not load existing map " + path)
            return
        log("loaded existing map " + path)
    else:
        if not les.new_level(path, False):
            error("could not create map " + path)
            return
        log("created map " + path)

    world = ues.get_editor_world()
    if world is None:
        error("no editor world after opening " + path)
        return
    ws = world.get_world_settings()
    cls = None
    try:
        cls = unreal.load_class(None, game_mode_path)
    except Exception:
        cls = None
    if cls is not None:
        ws.set_editor_property("default_game_mode", cls)
        log("%s: default game mode = %s" % (path, game_mode_path))
    else:
        warn("%s: class %s not available, leaving game mode override unset (config aliases apply)"
             % (path, game_mode_path))
    if not les.save_current_level():
        error("could not save map " + path)


# =============================================================================

def main():
    for d in (MATERIAL_DIR, AUDIO_DIR, MAPS_DIR):
        if not EAL.does_directory_exist(d):
            EAL.make_directory(d)

    steps = [
        ("surface material", build_surface_material),
        ("glow material", build_glow_material),
        ("sprite material", lambda: build_sprite_material("M_ArenaSprite", False)),
        ("sprite alpha material", lambda: build_sprite_material("M_ArenaSpriteAlpha", True)),
        ("particle materials", lambda: [build_particle_material("M_ArenaParticle" + n + ("" if t else "_1S"), b, two_sided=t)
                                        for n, b in (("Add", "add"), ("Alpha", "alpha"), ("Mod", "mod"), ("Darken", "darken")) for t in (True, False)]),
        ("corona material", lambda: build_particle_material("M_ArenaCorona", "add", True)),
        ("projector materials", build_projector_materials),
        ("sky face material", build_sky_face_material),
        ("ut2004 masters", build_ut2004_masters),
        ("ut2004 decoration masters", build_decoration_masters),
        ("audio", build_audio),
        ("MainMenu map", lambda: build_map("MainMenu", "/Script/OpenUT2k4.ArenaMenuGameMode")),
        ("Arena map", lambda: build_map("Arena", "/Script/OpenUT2k4.ArenaGameMode")),
    ]
    # OPENUT2K4_GENERATE_ONLY="sprite,glow" rebuilds only the steps whose label contains one of the words.
    only = [w.strip() for w in os.environ.get("OPENUT2K4_GENERATE_ONLY", "").split(",") if w.strip()]
    if only:
        steps = [s for s in steps if any(w in s[0] for w in only)]
    for label, fn in steps:
        try:
            fn()
        except Exception as ex:
            import traceback
            error("%s failed: %s\n%s" % (label, ex, traceback.format_exc()))

    labels = [label for label, _ in steps]
    for d, used in ((MATERIAL_DIR, any("material" in l or "masters" in l for l in labels)), (AUDIO_DIR, "audio" in labels)):
        if used:  # a partial run leaves the other files alone
            EAL.save_directory(d, only_if_is_dirty=False, recursive=True)

    if _errors:
        raise RuntimeError("GenerateContent finished with %d error(s)" % len(_errors))
    log("done, all content generated")


main()
