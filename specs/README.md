# SmartShelf specification-driven development

The [SmartShelf inventory spec](001-smartshelf/spec.md) defines what the shelf must do. Its [implementation plan](001-smartshelf/plan.md) defines the firmware and AWS interfaces. The [task list](001-smartshelf/tasks.md) gives the commit order and the checks for each commit. The [editable state machine](../docs/SmartShelf-state-machine.drawio) shows the row workflow.

When behavior changes, update the requirements, diagram and acceptance scenarios before editing the affected code. Work through one task group at a time. Run its checks, record the results in the task list, and commit that group with the listed commit message.

Review the state machine before starting firmware work. The project owner will train the Edge Impulse model separately and provide the export for the later integration commit.
