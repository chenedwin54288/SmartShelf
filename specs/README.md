# SmartShelf specification-driven development

The [SmartShelf inventory spec](001-smartshelf/spec.md) defines the current behavior and acceptance scenarios. Its [implementation notes](001-smartshelf/plan.md) describe the firmware and AWS interfaces. The [running sequence](../ppt/ShelfSense-running-sequence.md) and [editable state machine](../ppt/ShelfSense-state-machine.drawio) describe the current workflow. The [development checkpoints](001-smartshelf/tasks.md) and [original diagram](../ref/docs/SmartShelf-state-machine.drawio) record earlier iterations.

When behavior changes, update the requirements, diagram and acceptance scenarios before editing the affected code. Work through one task group at a time. Run its checks, record the results in the task list, and commit that group with the listed commit message.

## Engineering rules

- Write clear code with descriptive names, straightforward control flow, and explicit interfaces. Reuse existing logic where it fits. Comment hardware assumptions and other decisions that the code alone cannot explain.
- Keep the firmware efficient for the ESP32. Avoid redundant captures, allocations, network requests, and flash writes. Measure timing and memory when tuning performance, and favor the simplest implementation that meets the requirements.
- For every change, trace its dependencies and the components that depend on it. Review affected callers, shared interfaces, persisted data, firmware configuration, AWS message contracts, and dashboard behavior as applicable. Update dependent code, specs, and tests together. Verify the affected path end to end before marking the task complete, and record any checks that require hardware or cloud access.

Review the state machine before starting firmware work. The project owner trains the Edge Impulse model separately. Install the supplied Arduino export to build the camera sketches.
