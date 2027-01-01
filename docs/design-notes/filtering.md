# Filtering

This design note describes how the user can choose which events are visible.  
It builds on the concepts of the [Event Class Definition](../event-class.md) and the [Architecture Overview](../architecture-overview.md).

---

## Motivation

Tagliatelle is meant to replace a proprietary legacy software, which has the following filtering options:

- each attribute, except the message, can be restricted to a set of values (`in`), or to anything but a set of values (`not in`)
- the message can be restricted by a single expression, which is either plain text or a regular expression

An event is visible if it meets all of these restrictions.

This is easy to use, and it is good enough to narrow the events down to one particular subset. The problem is showing two distinct subsets at the same time, for example:

- the startup events of `AlarmManager`
- the remote procedure calls (RPC) of `DeviceManager`

The user has to allow both components and both categories, so the startup events of `DeviceManager` show up, too, even though nobody asked for them.

Tagliatelle should be able to do everything that the legacy software can, and also solve this problem, while remaining intuitive. A user must be able to build complex filters on the UI, without typing in SQL-like queries by hand.

---

## Concepts

The user describes each subset of events with a **filter**, which is made up of **conditions**. Each filter is placed in a **layer**, which either shows or hides the matching events. All the layers together are called the **view**.

### Condition

A condition restricts a single attribute:

- **Enum and numeric fields:** the value is `in` or `not in` a set of values, e.g. `Severity in { Warning, Error }` or `ThreadId in { 12, 34 }`.
- **Text fields:** the text is compared to a set of expressions, each of which is either plain text or a regular expression. The user can select whether the text has to **match any** or **match all** of them, and can also **invert** the condition:

  | | Normal | Inverted |
  |---|---|---|
  | **Match any** | at least one expression matches | no expression matches |
  | **Match all** | every expression matches | at least one expression does not match |

- **Timestamps:** the time of the event is within a time window. The details are [not worked out yet](#open-questions).

### Filter

A filter is a set of conditions, at most one for each attribute. An event matches the filter if it meets **all** of the conditions.

Attributes without a condition are not restricted, so a filter without any conditions matches every event.

Filters can be named, saved, and reused. A filter only tells *which events match*, not what should happen to them, so the same filter can be used to show events in one view, and to hide them in another.

### Layer

A layer tells *what to do* with the events that match its filter:

- A **show layer** makes them visible. Adding another show layer can only add more events, it never narrows down the others.
- A **hide layer** removes them, no matter which show layer they come from.

Layers can be switched off. Such a layer has no effect, but the user can bring it back without building it again.

### View

An event is visible if it matches **at least one** show layer, and **none** of the hide layers. Only the layers that are switched on count.

If there are no show layers, every event is visible, except for the hidden ones. Otherwise the list would be empty right after opening a log file.

It follows from these rules that:

- the order of the layers does not matter, unlike in graphics software, e.g. Photoshop
- an event is listed only once, even if it matches multiple show layers
- the visible events keep their usual [ordering](../event-class.md#event-ordering-and-determinism), they are not grouped by layer

---

## Example

This view solves the problem described in the [Motivation](#motivation), and also hides the heartbeat messages:

| Layer | Mode | Filter |
|---|---|---|
| *Alarm startup* | Show | `Component in { AlarmManager }`<br>`Category in { Startup }` |
| *Device RPC* | Show | `Component in { DeviceManager }`<br>`Category in { RPC }` |
| *Heartbeats* | Hide | `Message` matches `heartbeat` |

It has the following effect on these events:

| Component | Category | Message | Visible | Reason |
|---|---|---|---|---|
| AlarmManager | Startup | Loading rules | Yes | *Alarm startup* shows it |
| DeviceManager | RPC | GetStatus called | Yes | *Device RPC* shows it |
| DeviceManager | Startup | Loading drivers | No | No layer shows it |
| DeviceManager | RPC | heartbeat sent | No | *Device RPC* shows it, but *Heartbeats* hides it |

---

## What Can Be Expressed

A view with a single show layer works the same way as the legacy software. To see several distinct subsets at once, the user adds a show layer for each of them.

For enum and numeric fields, this is enough to select any combination of values, although a complicated one may take several layers.

Text fields are more limited, because a filter can only have one condition for each of them, so it cannot both require and exclude expressions. For example, finding the messages that contain `timeout`, but not `retry`, needs a regular expression.

### Why Hide Layers Are Needed

Switching off a show layer is not enough to hide its events: they remain visible if they match another show layer.

Without hide layers, the user would have to exclude the unwanted events from the filter of every show layer, one by one. In the example above, a new show layer could bring the heartbeats back, unless its filter excludes them, too.

---

## Relation to the Engine

- **Versioning:** the view is part of the visualization pipeline. Changing which events it selects (e.g. by switching a layer on or off) leads to a new Visualization List with an incremented [view ID](sessions-and-versions.md#version-of-the-visualization-list). Saving or renaming a filter does not.
- **Dynamic enums:** the view is kept when the pool is cleared, but the same value may get a different ID afterwards. Therefore conditions have to refer to these values by their text. They may also refer to values that do not occur in the current set of events.

---

## Open Questions

- **Time window:** should it be a condition of a filter, like the others, or should it restrict the whole view at once? As a condition, it would have to be repeated in the filter of every show layer to narrow down the whole view.
- **Editing a saved filter:** should it change the layers that already use it, or do layers have their own copy?
- **Attributes with multiple values:** can an event have more than one value for the same attribute, e.g. multiple trace flags? The event class has no such attribute type yet, and `in` would need a precise meaning for it (any or all of the values).
