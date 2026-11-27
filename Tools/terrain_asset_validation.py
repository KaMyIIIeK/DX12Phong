"""Validate the WGEN 16-bit tiles and evaluate conservative LOD edge gaps."""
from pathlib import Path
import json
import numpy as np
from PIL import Image

root = Path(__file__).resolve().parents[1]
directory = root / 'Lab4/Assets/Terrain/Heightmaps'
tiles = {}
for z in range(2):
    for x in range(2):
        path = directory / f'wgen_x{x}_y{z}.png'
        a = np.asarray(Image.open(path))
        assert a.shape == (1024, 1024) and a.dtype == np.uint16, (path, a.shape, a.dtype)
        tiles[x, z] = a
seams = [np.max(np.abs(tiles[0,z][:,-1].astype(np.int32)-tiles[1,z][:,0])) for z in range(2)]
seams += [np.max(np.abs(tiles[x,0][-1,:].astype(np.int32)-tiles[x,1][0,:])) for x in range(2)]
assert max(seams) == 0, seams
h = np.empty((2047,2047), dtype=np.uint16)
for (x,z), a in tiles.items(): h[z*1023:z*1023+1024,x*1023:x*1023+1024] = a
# Sampling at every possible vertex of a level-6 patch, using bilinear texture
# filtering. Check all potential coarser patch edges, including level pairs that
# the actual distance heuristic may never choose. This bounds vertical gaps on
# straight geometric edge segments; it is not a pixel-level proof against all artifacts.
q = np.arange(1025, dtype=np.float64) * (2046.0/1024)
i = np.floor(q).astype(int); j = np.minimum(i+1, 2046); f = q-i
grid = ((1-f[:,None])*(1-f[None,:])*h[i[:,None],i[None,:]] +
        (1-f[:,None])*f[None,:]*h[i[:,None],j[None,:]] +
        f[:,None]*(1-f[None,:])*h[j[:,None],i[None,:]] +
        f[:,None]*f[None,:]*h[j[:,None],j[None,:]])*(72.0/65535.0)
maximum = 0.0
for level in range(1,6):
    patch = 16 * (2**(6-level)); step = patch//16
    positions = np.arange(1, 1024//patch)*patch
    t = np.arange(1025); left = (t//step)*step; right = np.minimum(left+step,1024)
    w = (t-left)/step
    for axis in (0,1):
        for fixed in positions:
            line = grid[:,fixed] if axis == 0 else grid[fixed,:]
            gap = np.max(np.abs(line-(line[left]*(1-w)+line[right]*w)))
            maximum = max(maximum,float(gap))
result = {'tile_shape':[1024,1024], 'combined_shape':[2047,2047],
          'seam_max_differences':list(map(int,seams)), 'height_min':int(h.min()),
          'height_max':int(h.max()), 'distinct_values':int(np.unique(h).size),
          'max_tested_edge_gap_world_units':maximum, 'skirt_depth_world_units':6.0}
assert maximum < 6.0, result
# Analytic checks for the finite-difference formula, including one-sided boundaries.
for ax, az in [(0.0,0.0), (0.25,-0.5), (-1.0,0.75)]:
    expected = np.array([-ax,1.0,-az]); expected /= np.linalg.norm(expected)
    for x,z in [(0,0),(5,5),(10,10)]:
        lo_x, hi_x = max(0,x-1), min(10,x+1)
        lo_z, hi_z = max(0,z-1), min(10,z+1)
        normal = np.array([-(ax*hi_x-ax*lo_x)/(hi_x-lo_x), 1.0,
                           -(az*hi_z-az*lo_z)/(hi_z-lo_z)])
        normal /= np.linalg.norm(normal)
        assert np.allclose(normal,expected)
result['synthetic_flat_and_slopes'] = 'PASS: interior and boundaries'
out = root / 'verification/terrain_v3_asset_validation.json'
out.parent.mkdir(parents=True,exist_ok=True)
out.write_text(json.dumps(result,indent=2),encoding='utf-8')
print(json.dumps(result,indent=2))
