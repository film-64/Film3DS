# RAW shutter runtime

The production shutter enters through VIEW A, R or touch. The working baseline is
`minmain` at `e36f9c8` plus the local exposure and transition fixes. The separate
dirty checkout does not supply production code.

## Baseline defects

- The core computed separate acquisition and recovery results, but the platform
  flattened them. The worker inferred RAW validity from the output pointer and
  closed the camera again for any error, including a recovered frame timeout.
- A missing trace stream blocked capture and debug logging dereferenced it.
- A transient register-service failure latched the entire preparation epoch.
- Recovery unconditionally rewrote all saved geometry even if a partial switch
  had never attempted it.

## Registered boundaries

VIEW shutter and the RAW transaction are camera compute. Preview preparation and
explicit reprepare are read-only camera compute. Stop and file publication are
side effects. The camera paths use Film3DS local trace and have no LaneAdmission
or override. DNG validity remains independently checked by the storage reader.

## Call chain and ownership

```mermaid
flowchart TD
    Input["VIEW key or touch"] --> Gate["capture_photo checks current RAW readiness"]
    Gate -->|Blocked| Preview["UI continues preview"]
    Gate -->|Admitted| Worker["One shutter worker takes camera ownership"]
    Worker --> Setup["Platform stops preview, sets VGA and verifies exposure owner"]
    Setup --> Capture["Core locks, receives native gate, switches format and retains first RAW"]
    Capture --> Restore["Core rolls back by journal and confirms native recovery"]
    Restore --> Release["Platform restores view zoom or abandons and quarantines"]
    Release -->|RAW valid| Save["Worker writes and verifies DNG, with explicit sidecar only"]
    Release -->|RAW invalid| Join
    Save --> Join["UI joins worker and reports camera and file outcomes"]
    Join -->|Usable camera| Preview
    Join -->|Camera lost| Closed["Camera unavailable"]
```

| Boundary | Operations and owner | Failure exit |
| --- | --- | --- |
| Preview handoff | UI owns two aligned YUV preview buffers and one receive event. The worker takes camera ownership, stops/clears CAM and checks busy=false before releasing them. An explicitly requested F3Y may already own a separate copy of the last completed 614,400-byte VGA YUV frame. | An unproven stop abandons CAM without a second stop or register restore. DMA memory is quarantined until exit. |
| Platform setup | Set VGA transport if required. Native opens one cam:c session. Manual borrows the session already held by its exposure lock. Verify Native's MCU A24F and A11D or Manual's exposure hold. Read CAM AE/AWB flags and allocate one aligned DMA region with a guard. | No frame substitutes for a failed precheck. A proven idle camera with a transient pre-change failure can keep its settings and resume. Lost ownership is reported separately. |
| Sensor snapshot | Read sequencer A102, disable firmware AE/AWB only where required and read back flags. Read fine 3014, coarse 3012 and channel gains 3056/58/5A/5C. Cached native geometry comes from current-epoch preparation. | With an incomplete sensor snapshot, restore only the automation flags/settings. Skip sensor register writes. |
| Gate | Clear sequencer bits, read A102 back, receive one native frame, then verify live coarse/fine/gains/seq. | Skip RAW on any failure. |
| RAW | Journal attempts to program 3006, 3008, 321C, 3330 and 3400. Confirm format before receiving once. Check low2 and post-frame geometry/exposure hold. | A lost or invalid first RAW is a shot failure. There is no alternate or replacement receive. |
| Each receive | The transaction reuses its guarded DMA region. Fill and flush it, arm one event before CAM start, wait for the event and strict receive completion, stop/clear/check idle, close the handle and invalidate the cache before touching received bytes. Only RAW groups produce an owned heap image copy. | Timeout on the same receive is allowed to end the shot. A successful recovery leaves the camera usable. Without idle proof, skip restore writes and quarantine DMA. |
| Recovery | Restore potentially changed exposure words and attempted geometry in reverse order, then the sequencer. Verify controls, restore CAM AE/AWB and Native compensation/window with the same cam:c session, receive one VGA confirmation, and restore view zoom. | The transaction closes the session only when it owns it. If recovery fails, the backend abandons CAM. A separately validated RAW still transfers to the worker. |
| DNG and join | Worker owns the heap RAW until save result is joined. Writes one file to a temporary sibling, patches the standard digest, closes, publishes without replacement, then reopens to verify exact samples and digest. | Write failure never appears as saved. A committed file with readback failure remains visible as committed but unverified. The UI separately reports whether CAM recovered. |

Preparation has its own states (unprepared, preparing, ready, retryable,
unsupported and lost). Only a current-epoch ready result permits an acquisition.
A transport read failure can be explicitly reprepared with SELECT+L in VIEW.
Manual gain drift invalidates RAW and manual readiness even when the camera
can return to preview.
The next normally completed preview performs one read-only preparation. It
does not fire a shutter. Unsupported geometry, a foreign epoch, and loss of
manual/native ownership do not become retryable.

The no-log path keeps all the same checks and writes. Log output is optional
even in debug mode. A valid frame survives camera loss. The VIEW worker and QA
may save it, and the command console may retain it for explicit SOURCE.

## Hardware steps and outstanding proof

| Step | Safety claim in this build | Evidence and remaining limit |
| --- | --- | --- |
| Idle stop and receive completion | Stop/clear plus strict busy=false authorizes further register writes and buffer reuse. A successful event wait must also have valid finished=true. | Host injection covers a false completion, timeout, failed stop and no subsequent restore. Hardware traces establish the sequence for earlier versions. Isolating either proof still requires a hardware run. |
| Native gate | The gate advances the locked native state before RAW format changes. Coarse/fine/gains and sequencer are read immediately after it. No gate bytes are saved by ordinary shutter. | Historical paths retained this transition frame. No controlled on-device run isolates it, so it stays. |
| RAW controls/readback | Match width/height end registers, format, bypass and datatype before the first receive. Verify the same format and exposure after its guarded DMA completes. | Host injection distinguishes inability to arm, bad low2, partial programming, and post-hold drift. A shorter readback needs instrumented hardware comparison on each RAW owner. |
| Native confirmation | After restoration and native AE/window readback, prove native streaming once at VGA, then restore view zoom. | Retained from the known recovery protocol. Potentially merge with the first UI preview only after timing and recovery-error equivalence is shown. |
| Repeated stop | Each arm owns its own stop. A proven idle boundary is reused until the next arm attempt. A failed stop has one disposition and no stop retry. | Host traces count stops and assert that an unsafe RAW buffer is neither freed nor reused. Camera services are deactivated on loss. Hardware behavior after an unproven stop is still unmeasured. |

The fixed REAR1 profile is a device support boundary. Sensor ID, line count,
geometry, RAW format, and the negotiated VGA transfer unit are hardware proofs.
The source registry only identifies which entry point is allowed to perform the
operation. It does not attest DMA, register state, or file integrity. The
application validates sources at the public boundaries, and the transaction
checks current-epoch hardware proof independently. The VGA transfer unit is
registered once and shared by the backend check and receiver.

## Buffers and DNG

The current transaction already reuses one 614,656-byte aligned DMA region for
its three receives. The separate 614,400-byte RAW copy is needed because the
native confirmation reuses that DMA allocation and the writer runs after the
camera phase. 1× preview uses two 614,400-byte linear buffers, while 2× preview
uses two 153,600-byte buffers. Stopping preview releases its buffers before the
RAW allocation. An explicitly selected F3Y can keep a separate 614,400-byte
heap copy across these phases.

Keep per-shot allocation until a physical run measures allocator time and the
available linear-memory watermark. If allocation matters, test one camera-owned
guarded scratch region retained only across successful idle proofs. On loss of
proof its address leaves the pool permanently for that process. A separate RAW
ownership transfer still needs either the existing copy or a separate proven
idle DMA region for the native confirmation. Simply passing the current
DMA pointer to storage risks writing the confirmation frame instead.

DNG encoding walks the high8/low2 input once, generates the TIFF strip and MD5
in the same pass, then patches the digest in the temporary file. Publication is
no-replace through the SD archive service, or an atomic link on the host. The
writer closes before publication and the verifier streams the entire original,
checking every reconstructed sample and tag digest. Normal saves create no
thumbnail, cache, or Shot data. Write/close/space errors remove the temporary
file where the filesystem allows it. A sudden power cut can leave an abandoned
temporary outside Roll enumeration. There is no automatic cleanup or
power-loss durability guarantee. After publication a verify failure keeps the
original, flags it unverified, and advances the in-session number rather than
overwriting it. The host file-size-limit test injects a mid-stream write
failure and checks that neither the original nor the temporary survives it.

## On-device measurement plan

`SHUTTER_CONFIG` records the raw model code, New/Old model class, kernel, camera
worker core, and Luma-reported CPU clock/L2 where available. `SHUTTER_TIMING`
records microseconds from the HID scan that delivered the tap to first RAW arm,
post-hold RAW validity, camera disposition, DNG write completion, and DNG
verification completion. `-1` means the milestone was not reached. Camera
disposition and capture/write/verify statuses distinguish failures from
successful durations. The normal timer records no extra frames or hardware
waits. It includes the cost of logging that already occurs inside the transaction. Do not convert host fault-injection ticks to device latency.

Measure on an Old and New 3DS with SD and clock/L2 configuration noted. Keep
normal logging and Debug comparable. Record at least a warm series and separate
cold first shots per Native/Manual and 1×/2×. Keep individual rows plus median
and tail latencies. Recheck quick mode transitions, a rejected shutter during
preparation, explicit reprepare, verified file on recovery failure, failed
write, and successful repeat on the restored camera. A/B changes to gate,
readback, or recovery need independent, same-mode hardware runs and lossless
RAW/preview parity. No automatic capture loop was added for this.

## CPU and darkroom GPU audit

The shutter worker is pinned to application core 0 and runs at a lower priority
than the UI where that priority is permitted. Preview and capture are exclusive
phases. The pinned libctru headers describe system core 1 as requiring a
non-zero APT CPU-time grant for an extra thread. Other affinities must be checked
in the actual loader environment. No CPU-time, affinity or New 3DS speedup change
is needed for correctness. Keep the default clock/core settings until paired
physical runs on the same model separate CAM/SD time from CPU conversion time.
Memory flush/invalidate establishes cache consistency for camera or GPU DMA. That operation does not establish of higher throughput.

The shipping GPU output starts from a graded RGB16 canvas. On bilinear,
zero-sharpness paths, CPU prepares the padded photo texture, luma response and
grain maps. It flushes textures, submits gain/composition draws and reads back
one 256×256 RGBA8 tile per 254×254 output core. The CPU then invalidates,
validates orientation and copies RGB24 layout. Bicubic/nonzero sharpness use
an explicitly partitioned CPU resize/sharpen path with the selected grain
backend. Approximate GPU quantization is checked separately from CPU's exact
density path. JPEG still encodes the cached final crop on CPU.

With Debug enabled, the existing Darkroom A logs total preview time for both
selectable backends up to the completed render, before display texture upload.
On the full GPU output path it also records CPU preparation, texture
flush, command submission, synchronous transfer, queue/cache wait, readback
layout and output total. Synchronous transfer can include GPU execution and
fencing. It is not a standalone GPU service-time measurement. Partitioned
paths are marked and report an aggregate. No render is repeated by the timer.
Use the same photo, crop, recipe, look, grain seed/output size and cache
temperature for CPU/GPU pairs. This measures the real A path without inferring
its cost from a layer probe.

Historical New 3DS QA at 268 MHz with L2 off measured about 24.29 ms for the
256² synthetic three-layer test (21.65 ms prepare/upload + 2.64 ms compose/read)
and 28.24 ms at 512² (21.84 + 6.40 ms). The historical 2× resize path measured
177 ms GPU vs 4872 ms CPU on its resize fixture. The smaller resize failed its
quality threshold. Neither is an end-to-end RAW darkroom comparison.
[Historical hardware results](TEST_RESULTS.md)

Prioritize reducing the output-sized response workspace if preparation
dominates. It holds three float planes, float sigma, one response byte and one
mask byte per output pixel (18 bytes/pixel), plus a separate input-crop float
luma array. A tile-sized representation must preserve global sample positions,
edge support, seed and visible pixel parity. If synchronous transfer/wait
dominates, test a second fenced readback slot so CPU layout of tile N can
overlap GPU work on tile N+1, and account for another 256 KiB and any extra
target storage. Profile reusable response data only with cache keys that
include scene, geometry, strength, grain seed and profile. Keep separate
display pixels across look/grade changes. Keep CPU as the default and GPU
explicitly selectable until full-route quality, memory high-water and timing
data justify a change. No overlap, extra buffer pool or cache was added here.

### Register inventory

Each row is ordered within its phase. Addresses below are hexadecimal. Failed
reads can stop the phase early. Detailed debug traces retain the observed and
expected values when a check fails.

| Phase | Calls and addresses |
| --- | --- |
| Current-epoch preparation | Read sensor registers 0000, 3002, 3004, 3006, 3008, 3040, 300A for profile and read 321C, 3330, 3400 for native controls. Manual preparation also runs the Manual readback below. |
| Idle Native precheck | Read MCU A24F and A11D. Check the firmware base target and sequence mode for the last applied Native level. |
| Idle Manual precheck | Read CAM AE (1A). Verify MCU A102, A103, A104, A11D, A11F, A34E–A350, 221F; sensor 300A, 300C, 3014, 3012; MCU A355; sensor 3056, 3058, 305A, 305C, 32D4, 32D6, 32D8, 32DA. |
| Automation and exposure snapshot | Read CAM AE (1A) and AWB (1C). Read MCU A102, read current AE/AWB flags, set changed flags off and verify both. Read sensor 3014, 3012, 3056, 3058, 305A, 305C. |
| Native gate | Write and read MCU A102. Receive and stop once. Read 3012, 3056, 3058, 305A, 305C, MCU A102 and 3014. |
| RAW format and retained frame | Write 3006, 3008, 321C, 3330, 3400 in order and read all five. Arm, receive and stop once. After guard and low2 checks, read all five geometry fields plus the same exposure and MCU hold as the gate. |
| Recovery | Write saved 305C, 305A, 3058, 3056, 3012, then journaled geometry in reverse, then MCU A102. Check native geometry and exposure hold. Restore AE/AWB only when changed and verify both. For Native, apply the saved ROI and level and verify A24F/A11D. Arm, receive and stop native VGA once before restoring view zoom. |
| DMA bookkeeping | CAM stop/clear and strict CAM busy (03) proof before release. Every receive waits for its event and strict CAM finished (08) before invalidating the DMA cache and scanning the guard. |

### Verification by scope

- `tests/raw_app.c` exercises fail-closed source/epoch checks and recovery after
  each partial geometry write, including a simulated write applied before its
  IPC response fails.
- `tests/camera_exposure_boundary.c` exercises actual platform code against a
  controlled CAM/IPC model. It covers explicit reprepare, wait timeout, bad
  low2, precise stop/disposition counts, DMA quarantine, failed logging,
  acquisition timing order, preservation after camera loss, and write failure.
- `tests/standard_media.c` and `tests/dng_interop.py` check interruption,
  no-replace publication, corruption, sample identity and external DNG readers.
- The pinned ARM11 build verifies native compilation, 3DSX bounds and ROMFS.
  Hardware validation of CAM/SD/GPU timing and recovery remains separate.

### Native AE metering and Manual preview follow-up

The live VIEW presets are Global (640×480) and Center (160×120, centered at
VGA origin 240,180). D-pad Up selects Center and Down selects Global. Pressing
the same direction again leaves the window unchanged. The Y settings menu
and SELECT+Y can also select either preset. Historical F3Y records can still
contain other valid rectangles.

The previous implementation forced level zero before each nonzero command and
treated MCU A206 as an invariant. If a new zero readback differed from the
remembered zero in the same window, the requested level was never sent. A window
change discarded that previous zero comparison. A206 is the effective target.
In the existing deep probe, even at level zero it varied from 93 to 95 on the
front sensor while A24F remained 95 and A11D remained 1. The REAR1 Global →
Center report is consistent with this software rejection, but no trace from the
reported run proves which comparison triggered it.

The local driver dump shows `SetExposure` checking −5..+5, looking up the
signed level, and writing the base target to A24F and the preview sequence mode
to A11D. Both match the 11 levels measured by the deep probe on all three
sensors. The production REAR1 idle transaction now applies a changed window
first and sends the requested absolute level once. It verifies both firmware
registers after the command, before RAW lock, and during RAW restoration. Failed
edits can roll back once to the previously verified configuration. A failed
rollback leaves the camera unavailable. There is no time-based debounce or
window-specific software compensation range.

Exposure integration and gain remain firmware decisions. In the probe, REAR1
at +2 and +3 used coarse code 88 for both levels while green gain changed from
546 to 552; at +4 and +5 coarse code rose to 176 and 264. The front sensor at
+4 and +5 held coarse 528 and virtual gain 192 at the observed limit while the
base target still changed from 137 to 158. In the front sensor's zero-level
Global → Center test, coarse integration changed from 528 to 352 while A24F
remained 95. These measured limits do not establish an arithmetic overflow or
a REAR1 Global +3 ceiling. In the old REAR1 AE-on sweep, adjacent commands
were at least 20.5 seconds apart and the first A24F sample was 486–527 ms
after the command reply. It does not establish fast-input response, immediate
readback latency, or settled output at every ROI.

`film3ds.log` records the requested and previous levels, ROI, command and
readback timestamps, and exact failure stage. With the existing debug gesture,
it also records an idle snapshot of effective target, coarse/fine integration,
gain and AE index/virtual gain alongside their reported limits where available.
This snapshot is taken before preview restarts, and does not claim a settled
exposure. Compare individual button presses with rapid Global +2 → +3, Center
+3 → +5, then reverse through zero on the same scene. No gray chart or capture
is needed to diagnose a rejected edit.

`09401bfe` is the kernel wait timeout reported by continuous preview. The
timeout occurred after entering Manual, in preview, rather than at a DNG or
shutter step. Continuous preview now restores the start-then-arm order from
the previously tested r5 build. Single-frame Manual seed and RAW receive keep
their own arm-then-start order. A timeout logs exposure mode, manual settle
phase, remaining count, DMA slot and whether the event signaled before the
ordinary safe stop. Hardware still needs to verify Manual entry and the
final gain settle transition on this build.

### Camera restore hang and register session ownership

`Camera restore #0119` uses the pending image number. The UI shows this phase
while waiting for the shutter worker. START also waits for the worker before
camera and DMA resources can be released.

The archived camera module's registration table at `0x115068` contains the
`cam:c` name at entry `0x115080` and a maximum of one session at `0x115084`.
The registration loop at `0x10011a` reads that count and passes it to the
service manager. The linked SRV wrapper requests a session synchronously and
by default waits if the port is full. The former Native camera recovery path
attempted to open a second cam:c session while the first was still owned by
that same shutter worker. The socket-free host shim rejects that nested open
immediately and reproduces the failed ownership assertion. On a full blocking
port the request instead waits for the worker's own session to close.

The shutter now owns one Native session for the initial readback, snapshot,
RAW register operations, and Native AE restore readback. Manual preparation
and capture borrow the already open manual transport and leave its release to
the camera owner. No frame, receive order, DMA gate, retry, or shutdown
behavior changes. Host behavior tests enforce a one-session port, confirm the
three receive steps and DNG preservation on a returned restoration failure,
and exercise Manual prepare and capture with its original session still open.
Physical repeated shooting and normal exit remain separate acceptance checks.
