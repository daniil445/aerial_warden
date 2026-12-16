# RGB angle/pixel calibration

`model.json` is copied from the server's
`AI_Agent/models/telemetry/scale_z_linear_v1/model.json` and embedded by
`calibration.qrc`. The three `scale_z_*` source/header files are exact
copies of the canonical server sources. `calibratedprojection.h` only
loads the Qt resource; it contains no separate projection formula.

To synchronize another engine update, run on the development machine:

```powershell
python AI_Agent/tools/sync_client_calibration.py --client-dir C:/Dev_department/project_qt/AerialWarden
```

Rebuild the client afterward. The server production adapter calculates
target angles from the returned forecast `f_pos` with the same
`calibrated_pixel_to_offset()` helper. This avoids the previous mismatch
with the old RGB `TelemetryConvert` tables. The original inter-frame
`stepwise_shift()` is preserved as supplied.

The supplied model describes inter-frame image displacement, rather than
an absolute lens calibration. The client's angle/pixel mapping adopts its
reference-box displacement as the offset from the current optical axis.
This is a deliberate extension for target coordinates, clicks and the
overlay. It is shared by the production client/server and is not a
replacement for stateful frame-to-frame compensation.

Client elevation is already up-positive; raw telemetry tilt is negated
before reaching these functions, matching this model's `tilt_sign=-1`.
Azimuth wraps at 360 degrees. Zoom is clamped to 1..50, and off-camera
projections are bounded before conversion to integer pixels.

VideoWidget passes original decoded image dimensions to the projection
before converting to widget coordinates, so resizing the window does not
change calibration. Axis scale FOV uses the same projection.

This calibration was trained on RGB videos. IR retains its existing
six-level tables and pinhole projection on both sides; the client's
former one-way `kx` correction is removed.

`tests/calibration_test.pro` exercises all 50 RGB zooms, screen resizing,
pan wrap, forward/inverse mapping, canonical stepwise displacement, and
all six IR zooms. Pass a server `model.json` path to compare loaders too.
