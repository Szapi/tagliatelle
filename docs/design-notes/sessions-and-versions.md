# Sessions and Versions

This design note describes how the application is typically used, and what follows from that for the versioning of the Visualization List and for the lifetime of the data behind it.  
It builds on the concepts of the [Architecture Overview](../architecture-overview.md) and the [Processing Engine](../engine.md).

---

## Typical Usage

1. The user launches a fresh instance of the application. The Event Pool is empty, and a new **session** starts.
2. They import events from files into the pool.
3. They look for the information they need by changing the arguments of the visualization pipeline (e.g. filtering, labeling), and by using other, non-intrusive features (e.g. search). None of this adds events to the pool, or removes events from it.
4. When they have seen enough, they either:
   - close the application, which ends the session
   - clear the pool, but keep the visualization pipeline intact to inspect a new batch of events, which starts a new session

Real-time ingestion (e.g. from the network) fits into this model, too. From the user's perspective, the events that keep arriving are part of the same session (e.g. a debugging session).

---

## Version of the Visualization List

Each published Visualization List has a version, which tells what kind of change led to it.  
It consists of three integers:

- **Session ID**: incremented by disruptive modifications of the pool
- **Append ID**: incremented when new events are appended to the end of the pool
- **View ID**: incremented when the visualization pipeline changes

The IDs are never reset, not even when another one is incremented. For example, clearing the pool turns version 1.4.7 into 2.4.7: the unchanged view ID tells that the visualization pipeline is still the same.

| Operation | Incremented ID |
|---|---|
| Clearing the pool | Session ID |
| Importing files into a non-empty pool | Session ID |
| Importing files into an empty pool | Append ID |
| Live ingestion | Append ID |
| Changing the visualization pipeline (e.g. filtering) | View ID |

Importing files into a non-empty pool is disruptive, because the new events need to be merged with the current ones. The user may still consider it the same session: the session ID follows what happens to the pool, not the intent of the user.

### Live Ingestion Only Appends

Events from multiple sources may arrive out of order, but live ingestion must not disrupt the pool. Therefore it has some tolerance: it holds back the received events, and periodically commits those that are old enough. The threshold might be configurable, in milliseconds.

**Open question:** what should happen to the events that arrive even later than that (e.g. a device reconnects, and sends its backlog)? The application is geared towards offline browsing rather than real-time monitoring, so this is not decided yet.

---

## Lifetime of the Visualization List

Text fields are kept in a text storage, which belongs to the codec of the attribute. The UI reads the texts directly from there, without copying them.

The UI only reads events from the Visualization List, never from the pool, but the events of the list still refer to these texts. A list is unusable without its codecs, so **the list and everything it depends on are treated as one**: they are kept alive together, as long as the UI is using the list.

This matters whenever a new list replaces the previous one, even if only the filtering has changed. Clearing the pool is the case that affects the codecs, too.

When the pool is cleared, the texts are no longer needed, but they cannot be deleted right away: the UI might still be reading them to draw items on the screen. It is only safe to delete them after the new Visualization List is published, and the UI has updated its own state to it.

The Engine cannot know this on its own, so the UI has to signal it:

> I have started visualizing version X.Y.Z, I no longer need the previous versions.

This is why the version is essential for the application to work properly: it identifies the data that is still in use, and the data that can be destroyed to free up memory.

### Current Solution: Shared Ownership

Each published Visualization List is held by shared ownership (`std::shared_ptr`), and the list itself holds a reference to its codecs. This way lists of the same session can share their codecs.

- the Engine holds a reference to the list and the codecs while it is working with them, and can let go at any time
- the UI holds a reference to the list while it is visualizing it, which keeps the codecs alive as well, and lets go when it is ready
- the list and the codecs are each destroyed when nobody holds a reference to them anymore

Letting go of the reference is the signal itself, so the UI and the Engine can communicate without going through the message queue of the Engine.

The UI cannot hold a `std::shared_ptr` directly, so the C API will expose it as an opaque handle, with functions to acquire and release it.

After the pool is cleared, the UI is usually the last one to let go, so it would also have to destroy the list and the codecs. This could cause a visible stutter after a large session, so a dedicated thread will have to take over the cleanup later. It is too early for that now.

This is the cleanest solution as of now, but it might change in the future.
