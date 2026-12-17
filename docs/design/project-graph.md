# Design: the project graph

Status: **accepted; built** (2026-12-17: step 1, read-only, then step 2, editing). Step 8 of the UI review (docs/ui-review-2026-12-14.md,
2.4). The decisions are numbered PG1–PG12. The owner took every recommendation in section 7, and section 8 records
where the build differs from this design.

## 1. Goals and non-goals

The project graph shows the routing between tracks as cables. These are groups, sends, returns, sidechains and the
outputs of multi-output instruments, all of which the mixer and the inspector show today only as text.

Goals:

* One picture of where every track's sound goes, which answers "what feeds this?" and "where does this go?" at a
  glance.
* Routing is edited there, with the same commands the mixer and inspector use: sends and sidechain sends are added,
  removed and levelled, and tracks are moved into or out of groups.
* It reuses the graph view: its canvas, cables, fading, zoomed-out faces, breadcrumb and drill-in.
* A track node leads into that track's graph, so the graph view becomes one place for routing at every level: the
  project, then a track, then a voice graph or component.

Non-goals:

* New routing. The project graph shows and edits only what the model already has. Sending a track's main output to
  any bus other than its group stays a non-goal, as it is in groups-and-sends.md and mixer.md. Section 7 asks whether
  that should change.
* A routing matrix (Reaper) or table (Bitwig). The graph plus hover highlights (PG8) answers the same questions.
* Stored node positions. The layout is computed (PG4).
* MIDI between tracks. There is no such routing in the model.

## 2. What exists

* **Tracks** have one of six kinds: `instrument`, `audio`, `group`, `return`, `output` and `master`. Routing lives in
  these fields:
  * `parent`: the group a track's main output goes to, or 0 for the master. Groups nest.
  * `sends`: sends to returns (`targetNode` 0) and sidechain sends to a keyable node on any track (`targetNode` set;
    sidechain.md, K2), each with a level, pre or post fader, and on or off.
  * `source` and `mainOutput`: an output track plays what reaches one Track Output node of its source track
    (multi-output-instruments.md, MO4, MO12).
* **Commands:** `addSend`, `setSend`, `removeSend`, `groupTracks`, `ungroup`, `moveTracks` (with `parent`),
  `setTrackGain`, `setTrackPan`, `setTrackSwitches` and `setTrackFolded`.
* **Telemetry:** a peak meter per track (`meters`).
* **The graph view:**
  * xyflow nodes and cables.
  * An ELK layout along the signal (`elkGraph`, `signalOrder`).
  * Fading outside the selection's chain.
  * A zoomed-out face below 60 % (5a8c688).
  * `graphScope`, with a breadcrumb for voice graphs and components (`enterGraph`, `leaveGraph`).
* **The mixer** orders strips along the flow, members before their group (mixer.md, X2). It shows a strip's output as
  read-only text and its sends as knobs.

## 3. Decisions

**(PG1) It is a scope of the graph view, above the tracks.** Recommended. The breadcrumb gets a root crumb,
**Project**: "Project › Track 1 › Voice Instrument".

* Clicking Project shows the project graph. Leaving a track's graph with the breadcrumb or the exit door goes up to it.
* `graphScope` gains a project level: `{ project: true }`, beside the track and node levels it has now.
* The graph button opens the selected track's graph as now. Going up from there is one click.
* It is not a new window or centre view. The graph view is already where the user goes for "how is this wired", and
  the top bar keeps its buttons.

Alternative: a mixer tab, as Studio One's routing view sits by its console. This was not chosen because the mixer is
about levels and strips side by side, not cables.

**(PG2) One node per track.** It has a fixed width of about 180 px. From top to bottom:

* A header with the track's colour bar, a kind glyph (instrument, audio, group, return, output, master), its name, and
  M and S switches.
* A thin horizontal meter and a gain number, which drags like the dock's fader readout. A full fader doesn't fit and
  isn't needed: the mixer has those.
* The insert chain as a line of short names ("EQ · Comp · Delay"), cut off with a count ("+3"). Clicking it drills in
  (PG6).
* Ports, on the left for inputs and on the right for outputs (PG3).

Below 60 % zoom it shows the face that graph nodes already have, with only the name and the colour.

**(PG3) Cables are the routing, one style per kind:**

| Routing | From | To | Look |
| --- | --- | --- | --- |
| Main output | the track's **Out** port | its group's **In**, or the master's | solid, like audio cables |
| Send | a **Sends** port | the return's **In** | dashed, with a chip for the level ("−12 dB", "pre" when pre-fader) |
| Sidechain send | the same **Sends** port | a **Sidechain** port named after the keyed node ("Compressor sidechain") | dashed, with the same chip |
| Output track | one port per Track Output on the source ("Main", "Out 2") | the output track's **In** | solid |

* A track with output tracks shows a port per Track Output instead of Out, so a drum kit's outputs fan out to their
  own tracks. Its Main is the header-only case (MO12): the cable from Main goes to the Main output track.
* A send that is off is drawn faded, as a bypassed node is.
* A Sidechain port exists for each keyable node on a track, as on the node in the track's graph. A compressor and a
  gate on one bus each get their own.
* A track with no Sidechain ports and no inputs (an instrument or audio track) shows no left-side ports.

**(PG4) The layout is computed, left to right, and not stored.** Recommended.

* ELK's layered layout puts sources at the left: instrument and audio tracks, then output tracks, then groups (inner
  before outer), then returns, then the master at the right.
* This is the order of the mixer's strips (X2) and needs no model change, undo or file field.
* Within a column, tracks keep the arrangement's order, so they are where the user expects.
* Nodes can't be dragged, which keeps the layout honest.

Alternative: stored positions, which the track graph has. This was not chosen because a project of 40 tracks would need
arranging by hand, and every new track would land somewhere arbitrary. The arrangement already lets the user order
tracks.

**(PG5) Groups are drawn as frames, and folding works as it does elsewhere.** A group's members sit inside a frame
tinted with the group's colour, with the group's node at the frame's right edge, where the members' cables meet.

* Nested groups nest frames, using ELK's compound nodes.
* Folding a group (its ▾ in the frame's corner, the same `folded` the arrangement and mixer use) hides the members.
  Their cables then start at the frame's left edge, bundled into one cable with a count ("4 tracks"). A large project
  stays readable that way.

**(PG6) Drill-in.**

* A double-click on a track node, or a click on its chain line, opens that track's graph. The breadcrumb then reads
  "Project › Track 1".
* A double-click on a Sidechain port opens the track's graph with the keyed node selected.

**(PG7) What can be edited.** Recommended for the first version:

| Gesture | Effect | Command |
| --- | --- | --- |
| Drag from Sends to a return's In | adds a send (post-fader, at the default level) | `addSend` |
| Drag from Sends to a Sidechain port | adds a sidechain send | `addSend` with `targetNode` |
| Drag a send's level chip | sets its level; double-click types it | `setSend` |
| Select a send cable, then Delete; or its context menu | removes it | `removeSend` |
| Drag a track's Out onto a group's In or frame | moves the track into that group | `moveTracks` |
| Drag a track's Out onto the master | moves it out of its groups | `moveTracks` with `parent` 0 |
| Gain, M and S on the node | as in the mixer | `setTrackGain`, `setTrackSwitches` |

* A main-output cable can't be deleted: every track goes somewhere. It can only be dropped on another group or the
  master.
* Dropping Out onto a return or an instrument track is refused, with the same "not allowed" cursor the track graph uses
  for a wrong port.
* Moving into a group keeps the arrangement order rule that `moveTracks` already has: the track goes last in the group.

**(PG8) Hover and selection highlight the flow.** This is the review's "Highlight what feeds what" (2.3) for this view.

* Hovering a node lights its cables and the nodes upstream and downstream along them, and fades the rest, as the
  selection's chain does in track graphs.
* Selecting a node selects its track everywhere (`ui.selectTrack`): the arrangement, the inspector, the dock and the
  mixer follow. A view scrolls only when the track is off screen in it, as the review's selection rule asks.
* The dock shows the selected track's chain, as it does with the arrangement.

**(PG9) Live.** The meter and gain come from the telemetry already sent. While a send's level is automated, its chip
shows the level the automation plays (telemetry `automation`), as the dock's fader shows a played gain. Nothing new is
sent from the engine.

**(PG10) The master and the returns.** The master is always the rightmost node. Returns sit in a column just before it,
in their fixed order (groups-and-sends.md, R10). The master's chain line drills into its graph like any track's.

**(PG11) Empty and small projects.** A project with one instrument track shows two nodes and one cable. Nothing about
it needs special-casing. A project with no tracks shows the master and the hint "Add a track to see its routing".

**(PG12) The canvas's toolbar.** At project level it keeps Fit graph and the zoom controls. It hides the node tools
that don't apply: Layout (the layout is always computed), Align, Reset cables, Bypass selected, Group and Ungroup.
"Group" could later group the selected tracks (`groupTracks`), but it stays hidden at first so the button doesn't mean
two things.

## 4. How it is built

* **Model to graph:** a pure `projectGraph(project)` in `ui/src/graph/projectGraph.ts` returns nodes, ports and cables
  of the kinds in PG3, and the group frames. Unit tests cover:
  * groups and nesting;
  * sends on and off;
  * sidechain sends to two keyable nodes on one track;
  * output tracks;
  * folded groups bundling their members.
* **Layout:** `elkGraph` takes a variant for track nodes and compound group frames. It is computed when the routing
  changes, not on gain or meter changes.
* **View:**
  * `GraphView` picks the project or a track by `graphScope`.
  * A `TrackNodeView` node type draws PG2.
  * The cable components are reused, with a `send` style and a chip.
* **Editing:** connecting in `GraphView` maps a drop to PG7's commands through one `routeDrop(project, from, to)`, with
  tests for each case and each refusal.
* **No engine, model or file changes.**

## 5. Steps

1. **Read-only.** The scope, track nodes, cables for all four kinds, the computed layout with group frames and folding,
   drill-in, hover and selection. This gives the picture on its own.
2. **Editing.** Sends and sidechain sends added, levelled and removed; tracks moved into and out of groups; gain, mute
   and solo on the node.

## 6. Tests

* `projectGraph` and `routeDrop` unit tests, as in section 4.
* In the app, on copies of Demo and Phat synth:
  * the picture matches the mixer's I/O and sends sections;
  * a send added in the graph appears in the mixer, and the other way round;
  * moving a track into a group moves it in the arrangement;
  * undo restores each change.

## 7. Questions for the owner

1. **Where it lives (PG1):** a Project crumb above the tracks in the graph view (recommended), or a tab in the mixer
   window?
2. **Layout (PG4):** computed every time (recommended), or stored positions the user can drag?
3. **Main outputs:** keep them following group membership, so dragging Out onto a group moves the track into it (PG7,
   recommended)? Or allow a track's output to go to any group or return without moving it in the arrangement? The
   second is new routing, which needs model and engine work (an `output` field). It would be designed separately.
4. **Node content (PG2):** meter, gain, mute and solo, and the chain as text (recommended)? Or names only, leaving every
   control to the mixer?
5. **Steps (section 5):** read-only first, then editing (recommended)?

Answered (2026-12-17): the recommendation to each, with read-only first.

## 8. As built (step 1)

* **Scope.** `graphScope` is unchanged. A separate `projectGraph` flag in the UI store shows the project graph;
  `ui.showProjectGraph` sets it, and `ui.openTrackGraph` and `ui.enterGraph` clear it. The breadcrumb always starts with
  Project.
* **Layout.** It isn't ELK. Main outputs form a tree to the master, so `projectGraph` lays out columns and rows itself,
  synchronously:
  * Columns: sources at 0, an output track one past its source, a group one past its furthest member, then the returns,
    then the master.
  * Rows: the mixer's order, depth first, so a group's members are together and its frame is a box around them.
  * The order is the one PG4 asks for, and it is easy to test.
* **Folding.** A folded group's members are hidden, and cables from outside to them end at the group's In, whose label
  counts them ("In · 3 tracks"). Their sends leave from the group's Sends, one cable for each target, with a chip
  counting them ("2 sends"). The fold switch is on the group's node. It is the same `setTrackFolded` the arrangement
  uses.
* **Sidechain ports.** A track has one for each node that another track sends a key to, and for each dynamics
  processor and plugin with a sidechain bus. A modulation source's audio trigger gets one only once it is keyed, so a
  synth with many LFOs doesn't grow a column of ports.
* **Node content.** Mute and solo show as lit letters, and gain is a number. Making them controls is step 2. The chain
  line is the instrument and effects of a simple chain. For any other graph it lists its sound nodes from left to right.
* **Opening.** The view fits the selected track's flow at 60 % or more. Fit graph shows the whole project.
* **Not built yet:** PG6's double-click on a Sidechain port.

## 9. As built (step 2)

* **Drawing cables.** `routeDrop` in projectGraph.ts decides what a cable does, with a test for each case and each
  refusal:
  * Sends to a return's In, or to a Sidechain port, is `addSend`.
  * Out to a group's In is `moveTracks` into it, and Out to the master's In is `moveTracks` with parent 0.
  * Everything else is refused.
  * Every node but the master has a Sends port, so the first send can be drawn.
  * Only Out and Sends start a cable. The ports of a track with output tracks don't: those follow its Output to track
    nodes.
  * A refused drop is explained in the canvas's problem line ("Bass Drum 1 already goes there"), as in track graphs.
    The engine's own checks, such as feedback through returns, report their errors as usual.
* **Dropping on a frame** to move a track into a group isn't built: the group's In does it.
* **Send cables.**
  * A single send's chip is a drag number (`setSend`). It shows the played level while the level is automated (PG9),
    as the inspector does.
  * A click selects the cable, and Delete removes it.
  * The right-click menu has Pre-fader, Turn off/on and Remove send.
  * Bundled sends from a folded group aren't editable: unfold it to edit one.
* **Node controls.** Gain is a drag number, and M and S are switches. Below 60 % zoom the node's face covers them, as
  it covers graph nodes' controls.
