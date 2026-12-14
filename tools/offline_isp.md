# Mac ISP comparison

Run in FilmAEProbe with the offline environment and the host offline-scene target built.
The two arguments below are directories containing the eight packaged and three historical LUTs respectively.

```sh
py=build/offline-env/bin/python
"$py" tools/offline_isp.py "$packaged"/*.cube "$historical"/0[678]*.cube
"$py" tools/offline_isp_report.py
"$py" tests/offline_isp.py
```

The local build/isp/manifest.json records ordered LUTs, input hashes, register transitions,
host hash, phase means, trial parameters and scene range excursions. Only the archive5
D/F runs and ROLL0138 are eligible. The latter has no register-derived white balance.
Use fresh output files from a completed run. The optional look-cache used in tests must
have the same LUT ordering and full-frame RGB16 layout.

D fits four offsets to frame means against nominal powers of two, reserving +3.
This estimates an effective offset for this series. It does not determine the physical
sensor pedestal across temperatures or gain modes. F compares each native level to
level 0 within the same scene. The green gain code ratio is a hypothesis tested in
gain.csv. No core composite register is decoded as a new RAW multiplier.
AWB and IFP are normalized to green and tried after offset subtraction, separately,
jointly as a duplication control, and with reciprocal AWB. CCM uses the existing trial.

All trials decode full RAW before selecting (3+8x,3+8y). Only the pointwise default
grade is supported. Do not extrapolate to local processing, grain, GPU or JPEG.
looks.csv uses 4800 samples, counts endpoint fractions for any channel, and measures
mean CIEDE2000 against the same LUT and development EV with ISP trials disabled.
Endpoint values can be intentional. pairs.csv compares looks at 300 shared positions.
Both interpret the output as sRGB for a common comparison. drift.csv compares image
mean Lab coordinates between captures without assuming registration. Separate unstable
register groups. Neither small drift nor larger LUT separation proves color accuracy.
