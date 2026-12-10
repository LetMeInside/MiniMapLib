# Spline geometry and occlusion

Neutral `SplineGeometry` converts keyed points to cubic Bézier segments and supports linear and constant interpolation. Constant spans do not generate bridging ribbons. Adaptive de Casteljau sampling uses a fixed reference density of 0.08 px/cm, 1 px XY error and 10 cm height error, with default depth cap 8. These are map-surface tolerances, not recovered native mesh topology.

Authored profile alternatives retain their source order. Surface projection combines sampled centreline/tangents with supported lateral bounds and transforms. Ribbon edges use centreline Z; numerical UVs use cumulative sampled XYZ distance and cross-ribbon position. The scheduler selects the first numerically drawable alternative under its existing failure and terminal-omission rules.

MiniMap supplies its category-specific policy.  Generic numerical textured representations do not establish an authored textured walkway feature; the GPU route uses solid tint through the shared white texture.

Ordinary source quads and capture top heights supply downward-prism occluders before spline preparation, even when the sprite contributes no drawable Section triangles. Height-aware subtraction precedes XY Section clipping and preserves attributes at cuts. It is not an alpha-aware sprite mask, native mesh intersection, terrain occlusion or spline-to-spline visibility. Failed preparation is distinct from confirmed full occlusion. Cross-Section occluder completeness and final pixel fidelity are not guaranteed by conservative admission.

Current building pass order remains ordinary sprites, splines, then overlay-last sprites. Section scenes retain numerical geometry; immutable GPU owners retain derived world triangles and revision-matched atlas bindings. Draw uses the current projection without acquisition, painter sorting or mutable service access. See [Map Service Architecture](../Architecture/Map-Service-Architecture.md) for publication and resource lifetimes.


[Sampling](../../Src/MiniMapLib/Services/Map/Buildings/Visuals/SplineGeometry.h) · [Surface geometry](../../Src/MiniMapLib/Services/Map/Buildings/Visuals/SplineSurfaceGeometry.h) · [Occlusion](../../Src/MiniMapLib/Services/Map/Buildings/Visuals/SplineOcclusionGeometry.h)
