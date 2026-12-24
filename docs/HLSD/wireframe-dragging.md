# Dragging objects as wireframe boxes

## Purpose and scope

A 3D view that shows a detailed model draws all of it again for every step of the mouse while the model is dragged.
"Drag objects as wireframe boxes" (Preferences > Graphics, `drag_as_wireframe`, off by default) moves a wireframe box
instead: the object stays where it is until the button is released, and then goes where the box is.

It covers the drags that move, rotate or scale the selection with the mouse in Prepare and in the assembly view: an
object dragged directly, its copy dragged with the right button, and the grabbers of the Move, Rotate and Scale gizmos.
Fields, arrow keys and the other gizmos are unchanged, and with the option off nothing here runs.

## The drag itself is the same

The volumes of the selection are transformed during the drag exactly as without the option, so the tooltips,
snapping, and what the release writes to the model and to undo need no second path. Only drawing differs:

- **The scene** is drawn once, by `Selection::draw_at_drag_start()`, which puts the volumes back where `setup_cache()`
  found them, draws and restores them. `SceneCache` keeps the result, and every later frame of the drag copies it. It
  is drawn again when the view changes, as when the wheel zooms during a drag; the cache key leaves out the depth range
  of the projection, which follows the moving volumes and changes nothing on screen.
- **What moves** is drawn over it by `GLCanvas3D::_render_wireframe_drag()`: the boxes, the open gizmo, and the
  clearance outlines of printing by object. It is over the whole scene, because the cached image has no depth.

A change to the scene that comes from elsewhere during the drag shows after the release. `reload_scene()` replaces the
volumes, so it starts the wireframe drag over.

With "Reuse the 3D scene while idle" off there is no cache. The boxes look the same, but the scene is drawn every
frame and the drag is no faster.

## The boxes

There is a box for each selected instance, or for each part when parts are selected. It is the world bounding box where
the drag began, and it is drawn through what the drag has done to one of its volumes since. So it turns and stretches
with the drag instead of being the upright box around the result.
