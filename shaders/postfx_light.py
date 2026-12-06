"""Specialize the two MP3 post-processing programs measured in run 104."""
import re
import sys
from pathlib import Path


LITE = "(g_SpecConstants() & SPEC_CONSTANT_POST_LIGERO)"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"unexpected translated post shader near {old[:64]!r}")
    return source.replace(old, new)


def depth_effects(source):
    # The original always exports depth, including the neighbour selected at
    # subpixel edges. Move only fog transmission behind a uniform density test.
    fog = """float FogTransmission(float depth, float3 ray)
{
    [branch] if (globalFogParams.y == 0.0) return 1.0;
    float z = (dofProj.y * dofProj.x) * clamp(rcp((dofProj.x - depth * dofProj.x) + depth * dofProj.y), FLT_MIN, FLT_MAX);
    float3 pos = -z * ray;
    float t = (globalFogParams.x * -z) * ray.z;
    float dist = sqrt(abs(dot(pos.zxy, pos.zxy))) * globalFogParams.z;
    if (abs(t) > asfloat(0x38D1B717u)) {
        float integral = (1.0 - exp2(-t * asfloat(0x3FB8AA3Bu))) * clamp(rcp(t), FLT_MIN, FLT_MAX);
        dist *= integral;
    }
    return saturate(exp2((-globalFogParams.y * asfloat(0x3FB8AA3Bu)) * dist));
}

"""
    source = replace_once(source, "void main(", fog + "void main(")
    for old, depth in (("r0.z", "r4.z"), ("r0.x", "r0.w")):
        expr = f"saturate(exp2({old}))"
        source = replace_once(source, "ps = " + expr + ";",
                              f"ps = {LITE} ? FogTransmission({depth}, iTexCoord1.xyz) : {expr};")
    return source


def zoom_blur(source):
    # In the death effect this sample is replaced unconditionally by zero.
    old = next(line for line in source.splitlines() if 'r1.xy, float2' in line and 'DeathSampler' in line)
    source = replace_once(source, old, f"\t[branch] if (!{LITE} || !(deathIntensity.x > 0.0)) {{\n\t" + old + "\n\t}")
    # Original offsets 1..7 along the velocity. Use the centroids of families
    # {1,2,3}, {4,5,6}, {7}, retaining the original centre sample, weights
    # and addition order. The DOF sampler can differ from the centre's HDR.
    taps = re.findall(r'^\t\tr(?:5|6|7|8|9|10|11)\.xyz = tfetch2D\(DOFSampler[^\n]+;', source, re.M)
    if len(taps) != 7:
        raise ValueError("unrecognized zoom blur footprint")
    at = [f'{dest}.xyz =' for dest in ('r5','r6','r7','r8','r9','r10','r11')]
    if not all(token in line for token, line in zip(at, taps)):
        raise ValueError("unexpected zoom blur registers")
    # r10 contains two UV pairs until offset 2 is sampled. Consume before the aliases.
    cheap = '\n'.join([taps[0], taps[2], taps[5], '\t\tr6.xyz = r7.xyz;', '\t\tr8.xyz = r7.xyz;',
                       '\t\tr9.xyz = r10.xyz;', '\t\tr11.xyz = r10.xyz;'])
    block = '\n'.join(taps)
    return replace_once(source, block, f"\t\tif {LITE} {{\n{cheap}\n\t\t}} else {{\n{block}\n\t\t}}")


if __name__ == "__main__":
    for key, transform in (("7609817572cbc302", depth_effects), ("b306c013ce3d8240", zoom_blur)):
        path = Path(sys.argv[1]) / f"ps_{key}.hlsl"
        if path.exists():
            path.write_text(transform(path.read_text()))
            print(path.stem)
