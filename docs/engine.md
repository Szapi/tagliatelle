# Processing Engine Architecture

This document describes the internal architecture of the **Processing Engine**.  
It builds directly on the concepts defined in [Event Class Definition](event-class.md).

The primary goals of the Engine are:
- memory efficiency
- predictable performance
- stable data views
- support for both batch and future live ingestion

---

## Event Encoding and Storage

The Engine stores events as a collection of encoded structs, whose layout is derived directly from the **event class definition**.  
Each attribute type has a well-defined storage and encoding strategy.

---

### Timestamp

- Represented as a single `int64_t`
- Based on `std::chrono::system_clock::time_point`’s underlying representation
- Serves as the primary ordering key for all events

---

### Numeric Attributes

- Stored directly as their numeric type (typically integers)
- Examples:
  - process ID
  - thread ID

No additional encoding or indirection is applied.

---

### Enum Attributes

Both **dynamic enums** and **static enums** are encoded in the same way at runtime.

#### Representation

- Encoded as `uint64_t` integer IDs
- Backed by an internal dictionary

For each enum value, the Engine stores:
- a UTF-8 string representation
- a UTF-16 string representation

#### Rationale

- Raw event data (files, network) typically arrives as UTF-8
- The Flutter UI requires UTF-16 string views for rendering
- The number of enum values is expected to be relatively small
- Storing both representations avoids repeated conversions and simplifies zero-copy UI access

Encoding and decoding complexity guarantees are inherited from the event class definition.

---

### Text Fields

Text fields represent free-form Unicode text (e.g. log messages).

#### Representation

- Stored internally as UTF-16 only
- UTF-8 is **not** retained for text fields, as it would be redundant for UI usage

#### Size Limit

Most texts are expected to be short, so they are collected in pages, where they take no more memory than necessary.  
The event class defines the size of the pages, and the maximum size of the texts that are stored in them (see [Attribute Parameters](event-class.md#attribute-parameters)).

Texts above the limit are either stored separately, or truncated, depending on the event class.  
The same applies to dynamic enums.

#### Case-Insensitive Search Support

To support efficient case-insensitive searching and filtering, the Engine maintains an additional text buffer containing lowercase versions of text fields.

This buffer may be:
- generated lazily
- built incrementally in the background
- created on demand when a search operation is first requested

The exact strategy is an implementation detail.

---

### Invalid Input

Input is expected to be UTF-8. Invalid sequences are replaced by U+FFFD (the replacement character), and the number of affected lines is logged.

---

### Memory Stability and Live Ingestion

All text and enum storage must be **append-stable**:

- appending new events must not invalidate existing string views
- this is required to support future live event ingestion

This can be achieved using techniques such as:
- paged arrays
- chunked storage
- arena-style allocators with append-only semantics

As long as events are only appended to the end of the Event Pool, all previously issued views remain valid.

---

## Event Class Binding

The integrating codebase defines the event class as described in `event-class.md`.  
That definition **fully determines** how encoded events are laid out in memory.

### C++ Representation

On the C++ side, the event class is expressed using **template metaprogramming**:

- the attribute list is represented as a variadic template parameter pack
- the Engine uses this to derive storage, encoding, and ordering behavior at compile time

### C API Exposure

To expose the event class through a **C-compatible API**, the Engine uses **C++26 reflection**:

- the template-based event class definition is reflected
- a corresponding C-style struct definition is generated
- this struct is emitted into a separate header for consumption by the UI layer

This allows the Engine to remain strongly typed internally while presenting a stable, language-agnostic interface externally.