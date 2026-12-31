# Engine patches

Changes to `deps/tlRender`, applied by the APFX workflow after checkout. For a
local build, apply them the same way:

    git -C deps/tlRender apply ../../etc/apfx/tlRender-viewer-gamma.patch

- `tlRender-viewer-gamma.patch`: the viewer gamma is applied after the view
  transform, like the gamma of the Nuke viewer, on the graphics card and in
  the CPU path that exports and thumbnails use.
