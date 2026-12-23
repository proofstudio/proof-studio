# core/engine

The adapter between `core/domain` and Tracktion Engine: playback, rendering, sound cards, VST3 and CLAP hosting.

- The domain does not know Tracktion. `ProjectProjector` brings Tracktion's `Edit` to what `ProjectState` says.
- No display code here.
