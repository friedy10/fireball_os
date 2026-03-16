# Fireball OS — Microkernel Specification

**Version:** 0.1.0-draft
**Target:** AArch64 (ARMv8.2-A+)
**Classification:** POSIX-compatible capability-based microkernel

---

## Table of Contents

1. [Overview](#1-overview)
2. [Design Principles](#2-design-principles)
3. [Hardware Platform](#3-hardware-platform)
4. [Kernel Object Model](#4-kernel-object-model)
5. [Capability System](#5-capability-system)
6. [Inter-Process Communication](#6-inter-process-communication)
7. [Memory Management](#7-memory-management)
8. [Thread Scheduling](#8-thread-scheduling)
9. [Interrupt Management](#9-interrupt-management)
10. [System Call Interface](#10-system-call-interface)
11. [User-Space Architecture](#11-user-space-architecture)
12. [POSIX Compliance Layer](#12-posix-compliance-layer)
13. [Security Model](#13-security-model)
14. [Boot Sequence](#14-boot-sequence)
15. [Appendices](#appendices)

---

## 1. Overview

Fireball OS is a capability-based microkernel for AArch64 that provides a POSIX-compatible programming environment. The kernel is minimal: it manages capabilities, IPC, scheduling, and low-level memory objects. All higher-level OS services — filesystems, networking, process management, device drivers — run as unprivileged user-space servers communicating through typed IPC.

The capability model ensures that no process can access any kernel resource without holding an explicit, unforgeable token of authority. There is no ambient authority, no global namespace, and no superuser. POSIX compatibility is achieved through a set of cooperating user-space servers and a capability-aware C library.

### 1.1 Scope

The kernel provides exactly:

- Capability creation, delegation, and revocation
- Synchronous IPC (endpoints) and asynchronous signaling (notifications)
- Thread creation and priority-based preemptive scheduling
- Physical memory management via typed capabilities
- Virtual address space construction via page-table object capabilities
- Hardware interrupt routing to user-space handlers
- Timer multiplexing

The kernel does **not** provide:

- Filesystems, device drivers, or network stacks
- Process abstraction (this is a user-space concern)
- Dynamic memory allocation for its own use after boot
- System call multiplexing (e.g., ioctl dispatch)

---

## 2. Design Principles

**P1. Minimal kernel mechanism.** The kernel implements only mechanisms that require privilege (EL1). Policy lives in user space.

**P2. No ambient authority.** Every operation requires a valid capability. There is no UID 0, no global PID namespace visible to the kernel, and no implicit access.

**P3. Explicit resource accounting.** All physical memory is accounted for via Untyped capabilities. The kernel never allocates memory implicitly after boot. Kernel memory exhaustion is impossible by construction.

**P4. Least privilege by default.** Capabilities carry explicit rights bitmasks. Delegation can only restrict, never amplify.

**P5. Fail-safe defaults.** Operations without a matching capability fail with `FB_ERR_INVALID_CAP`. Capability lookup failures are silent to the caller (no information leakage about other address spaces).

**P6. Performance through simplicity.** The IPC fast path targets < 1 μs round-trip. Synchronous IPC with direct context switch avoids scheduler overhead for the common call/reply pattern.

---

## 3. Hardware Platform

### 3.1 Execution Model

| Exception Level | Usage |
|---|---|
| EL0 | User-space applications and servers |
| EL1 | Fireball microkernel |
| EL2 | Reserved for future hypervisor extensions (kernel runs at EL1) |
| EL3 | Platform firmware (outside scope) |

The kernel uses `SP_EL1` for its own stack. User-space threads use `SP_EL0`. On exception entry from EL0, the hardware saves state to `ELR_EL1` (return address) and `SPSR_EL1` (saved PSTATE).

### 3.2 Required ARM Features

| Feature | ARMv8 Extension | Usage |
|---|---|---|
| 4K translation granule | Base | Page tables |
| 48-bit virtual address | Base | TTBR0/TTBR1 split |
| 16-bit ASID | Base | TLB tagging, fast context switch |
| GICv3 | Base | Interrupt control via ICC system registers |
| PAN (Privileged Access Never) | v8.1 | Prevent kernel from accidentally accessing user memory |
| VHE | v8.1 | Optional; for future hypervisor mode |
| Pointer Authentication (PAC) | v8.3 | Kernel return address integrity |
| Memory Tagging (MTE) | v8.5 | Optional; heap safety for kernel and user space |

### 3.3 Virtual Address Space Layout

```
User space (TTBR0_EL1, per-process):
  0x0000_0000_0000_0000 — 0x0000_FFFF_FFFF_FFFF   (256 TiB)
  ├── 0x0000_0000_0001_0000   Program text (default load address)
  ├── [heap grows up]
  ├── [mmap region]
  └── 0x0000_00FF_FFFF_0000   Thread stacks (grows down)

Kernel space (TTBR1_EL1, shared across all processes):
  0xFFFF_FF00_0000_0000 — 0xFFFF_FF3F_FFFF_FFFF   Kernel image + rodata + data + bss
  0xFFFF_FF40_0000_0000 — 0xFFFF_FF7F_FFFF_FFFF   Kernel stacks (per-CPU, per-IRQ)
  0xFFFF_FF80_0000_0000 — 0xFFFF_FFBF_FFFF_FFFF   Physical memory linear map (1:1)
  0xFFFF_FFC0_0000_0000 — 0xFFFF_FFFF_FFFF_FFFF   Device MMIO mappings
```

TTBR0 is switched on every address-space change. TTBR1 is identical across all contexts. Kernel pages are marked global (`nG=0`) so they are not tagged with ASID and are never flushed on context switch.

### 3.4 Page Table Format

4-level page table with 4 KiB granule and 48-bit VA:

| Level | Index Bits | Entry Maps | Size |
|---|---|---|---|
| 0 | VA[47:39] | 512 GiB region | 512 × 8B = 4 KiB |
| 1 | VA[38:30] | 1 GiB (block) or next level | 4 KiB |
| 2 | VA[29:21] | 2 MiB (block) or next level | 4 KiB |
| 3 | VA[20:12] | 4 KiB page | 4 KiB |

Page table entries carry access permissions (AP), shareability (SH), memory attributes (AttrIndx → MAIR), accessed/dirty flags, and the execute-never bits (PXN, UXN).

---

## 4. Kernel Object Model

All kernel-managed resources are represented as typed objects. Each object type has a fixed or parameterized size. Objects are created by **retyping** raw physical memory (Untyped capabilities) and accessed exclusively through capabilities.

### 4.1 Object Types

| Type | Size | Description |
|---|---|---|
| **Untyped** | 2^n bytes (4 ≤ n ≤ 47) | Raw physical memory; retyped into other objects |
| **CNode** | 2^(r+5) bytes | Capability table with 2^r slots (r = radix) |
| **TCB** | 2 KiB (2^11) | Thread control block |
| **Endpoint** | 64 bytes (2^6) | Synchronous IPC rendezvous point |
| **Notification** | 64 bytes (2^6) | Asynchronous signaling word |
| **SchedContext** | ≥ 64 bytes | CPU time budget (MCS scheduling) |
| **Reply** | 64 bytes (2^6) | One-shot reply capability for call/reply IPC |
| **VSpace** | 4 KiB (2^12) | Top-level (Level 0) page table |
| **PageUpperDir** | 4 KiB (2^12) | Level 1 page table |
| **PageDir** | 4 KiB (2^12) | Level 2 page table |
| **PageTable** | 4 KiB (2^12) | Level 3 page table |
| **Frame** | 4 KiB / 2 MiB / 1 GiB | Physical memory frame (mappable) |
| **IRQControl** | Singleton | Authority to create IRQ handler capabilities |
| **IRQHandler** | Per-IRQ | Binds a hardware IRQ to a Notification |
| **ASIDControl** | Singleton | Authority to create ASID pools |
| **ASIDPool** | 4 KiB | Pool of 1024 ASID slots |
| **IOSpace** | Per-device | SMMU context for device DMA isolation |

### 4.2 Object Lifecycle

```
Untyped ──[Retype]──> Typed Object ──[Revoke parent]──> Destroyed
                          │
                     [Copy/Mint]──> Derived Capability
                          │
                     [Revoke]──> All derived caps destroyed
```

Objects exist as long as at least one capability refers to them. When the last capability is revoked or deleted, the kernel destroys the object and marks the backing memory as reclaimable in the parent Untyped.

---

## 5. Capability System

### 5.1 Capability Representation

A capability is a kernel-managed token stored in a CNode slot. Each slot is 32 bytes (2^5) and contains:

```
struct cap_slot {
    uint64_t  cap_type    : 5;    // Object type tag
    uint64_t  cap_rights  : 4;    // Access rights bitmask
    uint64_t  cap_badge   : 55;   // Badge value (for minted endpoint/notification caps)
    uint64_t  cap_ptr;            // Pointer to kernel object
    uint64_t  cap_extra;          // Type-specific data (size_bits, guard, radix, etc.)
    uint64_t  cap_cdt_parent;     // CDT parent link
    uint64_t  cap_cdt_child;      // CDT first-child link
};
```

Capabilities are **unforgeable**: user space never sees the raw representation. User space refers to capabilities by their **address** in the thread's CSpace — an integer index resolved through the CNode hierarchy.

### 5.2 Access Rights

| Right | Bit | Meaning |
|---|---|---|
| `FB_RIGHT_READ` | 0 | Read data (Recv on endpoint, read frame content) |
| `FB_RIGHT_WRITE` | 1 | Write data (Send on endpoint, write frame content) |
| `FB_RIGHT_GRANT` | 2 | Transfer capabilities through this endpoint |
| `FB_RIGHT_GRANT_REPLY` | 3 | Transfer reply capabilities only |

Rights are monotonically decreasing: a `Copy` or `Mint` operation can remove rights but never add them.

### 5.3 CSpace Structure

Each thread has a CSpace root — a capability to a CNode. Capability addresses are resolved by walking the CNode tree:

1. Start at the thread's CSpace root CNode.
2. Extract `radix` bits from the address as the slot index.
3. If the slot contains a CNode capability, consume its `guard` bits (must match the corresponding bits in the address), then descend using its `radix` bits.
4. Repeat until all 64 address bits are consumed.
5. The final slot is the resolved capability.

For a flat (single-level) CSpace with radix `r` and guard size `g`: `g + r = 64`.

### 5.4 CNode Operations

| Operation | Syscall | Description |
|---|---|---|
| **Copy** | `fb_cnode_copy(dst, dst_slot, src, src_slot, rights)` | Copy capability with rights mask |
| **Mint** | `fb_cnode_mint(dst, dst_slot, src, src_slot, rights, badge)` | Copy + set badge |
| **Move** | `fb_cnode_move(dst, dst_slot, src, src_slot)` | Atomic move (old slot emptied) |
| **Mutate** | `fb_cnode_mutate(dst, dst_slot, src, src_slot, guard_data)` | Move + change CNode guard |
| **Delete** | `fb_cnode_delete(cnode, slot)` | Delete single capability |
| **Revoke** | `fb_cnode_revoke(cnode, slot)` | Delete all CDT descendants |

### 5.5 Capability Derivation Tree (CDT)

The kernel maintains a tree tracking the lineage of every capability:

- **Retype** creates a parent→child edge from the Untyped cap to the new object cap.
- **Copy/Mint** creates a sibling relationship (both reference the same object).
- **Revoke(cap)** walks the CDT and deletes all descendants of `cap`, then resets the parent Untyped's allocation watermark if `cap` is an Untyped.

This provides safe, complete revocation: revoking an Untyped capability reclaims all memory it granted, transitively.

### 5.6 Badging

Endpoint and Notification capabilities can be **badged** via `Mint`. When a message is sent through a badged endpoint, the kernel delivers the sender's badge to the receiver in the `badge` field of the message info. This lets a server multiplex clients on a single endpoint.

---

## 6. Inter-Process Communication

IPC is the central mechanism for all OS services. Fireball provides two primitives: **synchronous endpoints** for request/response and **notifications** for asynchronous signaling.

### 6.1 Synchronous Endpoint IPC

An Endpoint is a rendezvous point. Senders and receivers block until a partner arrives. The kernel transfers data directly between threads with no intermediate buffering.

#### Message Format

Each message consists of:

- **Message registers (MRs):** Up to 64 machine words. The first 4 are transferred in CPU registers (`x2`–`x5`); the rest go through the thread's IPC buffer (a pre-mapped 4 KiB page).
- **Capability registers:** Up to 3 capabilities per message, placed in the IPC buffer's `caps_or_badges` array.
- **Message info word:** Encodes the message label (20 bits, application-defined), extra caps count (2 bits), caps-unwrapped count (3 bits), and message length in words (7 bits).

```
MessageInfo (64-bit):
  [63:44]  label           (20 bits, user-defined protocol tag)
  [43:41]  caps_unwrapped  (3 bits)
  [40:39]  extra_caps      (2 bits, 0–3)
  [38:32]  length          (7 bits, 0–120 words)
  [31:0]   reserved        (must be 0)
```

#### Operations

| Syscall | Semantics |
|---|---|
| `fb_send(ep, msg_info)` | Send on endpoint; block until receiver available; return immediately after transfer |
| `fb_recv(ep) → (msg_info, badge)` | Block until a sender arrives; receive message and sender's badge |
| `fb_call(ep, msg_info) → (msg_info, badge)` | Send + block for reply. The kernel creates a single-use Reply capability for the receiver |
| `fb_reply(msg_info)` | Send reply using the implicit Reply capability from a prior `fb_call` |
| `fb_reply_recv(ep, msg_info) → (msg_info, badge)` | Atomic reply + wait for next message. The primary server loop primitive |
| `fb_nb_send(ep, msg_info)` | Non-blocking send; silently drops if no receiver |
| `fb_nb_recv(ep) → (msg_info, badge)` | Non-blocking receive; returns empty if no sender |

#### Fast Path

The IPC fast path is taken when all of the following hold:

1. Message fits in registers only (≤ 4 words, 0 extra capabilities).
2. Sender uses `fb_call`, receiver uses `fb_reply_recv`.
3. Both threads are on the same CPU core.
4. Receiver has sufficient scheduling budget.
5. No pending interrupts require servicing.

On the fast path:
- The kernel validates the endpoint capability.
- Message registers are left in place (no copy needed — the context switch makes them visible to the receiver).
- The kernel performs a **direct context switch** from sender to receiver, bypassing the scheduler.
- Target: **< 0.8 μs round-trip** on Cortex-A55 class cores.

When any fast-path condition fails, the kernel falls through to the slow path, which handles IPC buffer copies, capability transfer, and scheduler invocation.

### 6.2 Notification Objects

A Notification is a word-sized signaling mechanism supporting many-to-one communication.

| Operation | Semantics |
|---|---|
| `fb_signal(ntfn)` | OR the capability's badge into the notification word |
| `fb_wait(ntfn) → badge` | Block until the word is non-zero, then atomically read-and-clear it |
| `fb_poll(ntfn) → badge` | Non-blocking: return the word and clear it; return 0 if empty |

**Interrupt delivery** uses notifications: an IRQHandler capability is bound to a Notification. When the hardware interrupt fires, the kernel ORs the IRQ's badge into the notification word, waking any waiting thread.

**TCB binding:** A Notification can be bound to a TCB. When a thread is blocked in `fb_recv` on an Endpoint and its bound Notification is signaled, the thread wakes and receives the notification instead. This allows a server to simultaneously wait for IPC messages and asynchronous events (interrupts, timers).

### 6.3 Shared Memory

For bulk data transfer, the preferred pattern is:

1. The server allocates Frame capabilities and maps them into a shared region.
2. The server transfers Frame capabilities (or pre-mapped buffer addresses) to the client via IPC.
3. The client maps the frames and performs direct reads/writes.
4. Coordination uses lightweight endpoint messages or notifications (offset, length, sequence numbers).

This achieves zero-copy data transfer for large payloads.

---

## 7. Memory Management

### 7.1 Untyped Memory

At boot, the kernel creates Untyped capabilities covering all available physical RAM (excluding the kernel image and reserved regions) and places them in the initial task's CSpace. Each Untyped has:

- A base physical address (naturally aligned to 2^n).
- A size of 2^n bytes.
- A watermark tracking the next free offset.
- A device flag (`is_device`) for MMIO regions (cannot be retyped into non-Frame objects).

### 7.2 Retype Operation

```
fb_untyped_retype(
    untyped,        // Source Untyped capability
    object_type,    // Target type (e.g., FB_OBJ_ENDPOINT)
    size_bits,      // For variable-size objects (CNode radix, Untyped sub-size)
    dest_cnode,     // Destination CNode
    dest_offset,    // First destination slot
    dest_depth,     // CNode depth for address resolution
    num_objects     // How many to create (sequentially allocated)
) → error
```

**Constraints:**
- The Untyped must have enough free space after its watermark.
- Objects are aligned to their natural size.
- Device Untypeds can only produce Frame objects.
- Retype into a sub-Untyped is allowed (for hierarchical memory delegation).

**Memory reclamation:** Calling `fb_cnode_revoke()` on an Untyped capability destroys all objects created from it (and all capabilities derived from those objects) and resets the watermark to zero.

### 7.3 Virtual Address Space Construction

User-space (typically the memory manager server) constructs address spaces using page-table object capabilities:

```
// 1. Create a VSpace (L0 page table)
fb_untyped_retype(ut, FB_OBJ_VSPACE, 0, cnode, slot, ...);

// 2. Assign an ASID
fb_asid_pool_assign(asid_pool_cap, vspace_cap);

// 3. Create and install intermediate page tables
fb_untyped_retype(ut, FB_OBJ_PAGE_UPPER_DIR, 0, cnode, slot, ...);
fb_page_upper_dir_map(pud_cap, vspace_cap, vaddr, vm_attrs);

fb_untyped_retype(ut, FB_OBJ_PAGE_DIR, 0, cnode, slot, ...);
fb_page_dir_map(pd_cap, vspace_cap, vaddr, vm_attrs);

fb_untyped_retype(ut, FB_OBJ_PAGE_TABLE, 0, cnode, slot, ...);
fb_page_table_map(pt_cap, vspace_cap, vaddr, vm_attrs);

// 4. Create and map a frame
fb_untyped_retype(ut, FB_OBJ_FRAME_4K, 0, cnode, slot, ...);
fb_frame_map(frame_cap, vspace_cap, vaddr, rights, vm_attrs);
```

### 7.4 VM Attributes

| Attribute | Meaning |
|---|---|
| `FB_VM_CACHEABLE` | Normal, write-back cacheable memory (default) |
| `FB_VM_DEVICE` | Device-nGnRnE (strongly ordered, for MMIO) |
| `FB_VM_EXEC_NEVER` | Set the UXN (user execute-never) bit |
| `FB_VM_KERN_EXEC_NEVER` | Set the PXN (privileged execute-never) bit |

### 7.5 Page Fault Handling

When a thread faults (data abort or instruction abort from EL0):

1. The kernel reads `ESR_EL1` (exception syndrome) and `FAR_EL1` (fault address).
2. The kernel constructs a fault IPC message containing the fault address, fault type (read/write/exec), and faulting instruction pointer.
3. The kernel sends this message to the thread's designated **fault handler endpoint** (configured in the TCB).
4. The fault handler (typically the memory manager) resolves the fault — e.g., allocates a frame, maps it — then replies to resume the faulting thread.

**Fault message format (4 MRs, fits fast path):**

| MR | Content |
|---|---|
| 0 | Fault type tag (`FB_FAULT_VM`, `FB_FAULT_CAP`, `FB_FAULT_UNKNOWN`) |
| 1 | Fault address (`FAR_EL1`) |
| 2 | Fault status (ISS bits from `ESR_EL1`: read/write, permission/translation) |
| 3 | Faulting PC (`ELR_EL1`) |

The reply message contains a single word: 0 to restart the instruction, or a non-zero error code to deliver a signal to the faulting thread.

### 7.6 ASID Management

- `fb_asid_control_make_pool(asid_control, untyped, cnode, slot)` — create an ASID pool (1024 ASIDs) from a 4 KiB Untyped.
- `fb_asid_pool_assign(pool, vspace)` — assign an ASID to a VSpace.
- The kernel stores the ASID in `TTBR0_EL1[63:48]` during context switch.
- TCR_EL1.AS = 1 (16-bit ASIDs, 65536 total across all pools).
- On ASID exhaustion, the kernel performs a generation rollover: full TLB invalidation (`TLBI VMALLE1IS`) and reassignment.

---

## 8. Thread Scheduling

### 8.1 Thread Model

The TCB is the kernel's only schedulable entity. Each TCB contains:

- Saved register context (31 general-purpose registers, SP, PC, PSTATE, TPIDR_EL0)
- FP/SIMD state pointer (lazy save/restore; 32×128-bit V registers + FPCR + FPSR)
- SVE state pointer (lazy; Z0–Z31, P0–P15, FFR at current VL)
- CSpace root capability
- VSpace capability
- IPC buffer frame capability and virtual address
- Fault handler endpoint capability
- Scheduling parameters (priority, scheduling context binding)
- Bound notification (optional)
- TLS base register (`TPIDR_EL0`)

### 8.2 Scheduling Policy

Fireball uses **priority-based preemptive scheduling** with **mixed-criticality support (MCS)**:

- **256 priority levels** (0 = idle, 255 = highest).
- Within the same priority, **round-robin** with configurable time slice.
- Each thread is bound to a **SchedContext** object that provides a CPU time budget:
  - `budget`: maximum execution time per `period`.
  - `period`: replenishment interval.
  - `extra_refills`: number of sporadic replenishments.
- A thread without remaining budget is demoted until its next replenishment.
- A thread without a SchedContext cannot run (passive threads, woken only by IPC).

### 8.3 Context Switch

On context switch from thread A to thread B:

1. Save A's general-purpose registers to A's TCB.
2. If A used FP/SIMD since last save, save FP/SIMD state. Set CPACR_EL1 trap bits to detect next use.
3. If A used SVE since last save, save SVE state.
4. If A and B have different VSpaces: write B's TTBR0_EL1 (includes ASID). No TLB flush needed if ASIDs differ.
5. Restore B's general-purpose registers.
6. If B has pending FP/SIMD state, optionally restore eagerly or defer to trap-on-first-use.
7. `ERET` to B's saved `ELR_EL1` and `SPSR_EL1`.

### 8.4 Multi-Core (SMP)

- Each CPU core runs its own scheduler instance with per-core run queues.
- Threads are **affinity-pinned** to a core by default; explicit migration via `fb_tcb_set_affinity()`.
- Inter-processor interrupts (IPIs) via GICv3 SGI (Software Generated Interrupts, IDs 0–15) for:
  - Rescheduling requests.
  - TLB shootdown (`TLBI` broadcast via inner-shareable variants).
  - Remote IPC wakeup.

---

## 9. Interrupt Management

### 9.1 GICv3 Initialization

At boot, the kernel:

1. Sets `ICC_SRE_EL1.SRE = 1` (enable system register interface).
2. Configures `ICC_PMR_EL1 = 0xFF` (allow all interrupt priorities).
3. Sets `ICC_IGRPEN1_EL1 = 1` (enable Group 1 interrupts).
4. Configures the GICD (Distributor): enables SPIs, sets routing and priority.
5. Configures per-CPU GICR (Redistributor): enables PPIs (timer, PMU), clears pending.

### 9.2 Interrupt Handling Flow

1. IRQ arrives at the CPU; enters the kernel via exception vector at offset `0x480` (IRQ from lower EL) or `0x280` (IRQ during kernel execution).
2. Kernel reads `ICC_IAR1_EL1` to acknowledge and get the INTID.
3. Kernel masks the interrupt at the GICD/GICR level.
4. If INTID has a bound IRQHandler → Notification binding: kernel signals the notification (ORs the IRQ badge).
5. Kernel writes `ICC_EOIR1_EL1` to signal end-of-interrupt.
6. Kernel returns from exception (possibly to a newly-unblocked interrupt handler thread).

### 9.3 User-Space Interrupt Handling

```
// Server setup (done once):
irq_handler_cap = fb_irq_control_get(irq_control, irq_number, cnode, slot);
fb_irq_handler_set_notification(irq_handler_cap, notification_cap);

// Server loop:
loop {
    badge = fb_wait(notification_cap);
    // Handle interrupt(s) indicated by badge bits
    // Access device registers via mapped MMIO frame capabilities
    fb_irq_handler_ack(irq_handler_cap);  // Unmask the IRQ
}
```

### 9.4 Timer

The kernel uses the ARM Generic Timer (CNTPCT_EL0 / CNTP_TVAL_EL0 / CNTP_CTL_EL0) for:

- Preemption tick generation (scheduling time slices).
- SchedContext budget enforcement.
- User-visible timeout on IPC operations: `fb_recv_with_timeout(ep, timeout_ns)`.
- The kernel does not provide a general-purpose timer service; user-space timer servers multiplex virtual timers over the kernel's timeout mechanism.

---

## 10. System Call Interface

System calls are invoked via the `SVC #0` instruction from EL0. Arguments are passed in registers:

| Register | Purpose |
|---|---|
| `x0` | Capability address (destination/source object) |
| `x1` | MessageInfo (for IPC) or operation-specific argument |
| `x2`–`x5` | Message registers MR0–MR3 (IPC) or operation arguments |
| `x6` | Syscall number |
| `x7` | Reserved (reply capability slot for `fb_call`) |

Return values:

| Register | Purpose |
|---|---|
| `x0` | Error code or MessageInfo (for IPC) |
| `x1` | Badge (for IPC receive) or operation-specific return |
| `x2`–`x5` | Message registers MR0–MR3 (IPC receive) |

### 10.1 Syscall Table

| Number | Name | Description |
|---|---|---|
| 0 | `fb_send` | Synchronous send on endpoint |
| 1 | `fb_recv` | Synchronous receive on endpoint |
| 2 | `fb_call` | Send + wait for reply |
| 3 | `fb_reply` | Reply to caller |
| 4 | `fb_reply_recv` | Atomic reply + receive |
| 5 | `fb_nb_send` | Non-blocking send |
| 6 | `fb_nb_recv` | Non-blocking receive |
| 7 | `fb_signal` | Signal a notification |
| 8 | `fb_wait` | Wait on notification |
| 9 | `fb_poll` | Non-blocking poll on notification |
| 10 | `fb_yield` | Yield remaining time slice |
| 11 | `fb_untyped_retype` | Retype untyped memory into objects |
| 12 | `fb_cnode_copy` | Copy a capability |
| 13 | `fb_cnode_mint` | Copy + badge a capability |
| 14 | `fb_cnode_move` | Move a capability |
| 15 | `fb_cnode_mutate` | Move + change guard data |
| 16 | `fb_cnode_delete` | Delete a capability |
| 17 | `fb_cnode_revoke` | Revoke all derived capabilities |
| 18 | `fb_tcb_configure` | Set TCB's CSpace root, VSpace, IPC buffer, fault EP |
| 19 | `fb_tcb_set_registers` | Set a thread's saved register state |
| 20 | `fb_tcb_read_registers` | Read a thread's saved register state |
| 21 | `fb_tcb_resume` | Resume a suspended thread |
| 22 | `fb_tcb_suspend` | Suspend a thread |
| 23 | `fb_tcb_set_priority` | Set scheduling priority |
| 24 | `fb_tcb_set_affinity` | Set CPU affinity |
| 25 | `fb_tcb_bind_notification` | Bind notification to TCB |
| 26 | `fb_sched_context_bind` | Bind a SchedContext to a TCB |
| 27 | `fb_sched_context_configure` | Set budget/period parameters |
| 28 | `fb_frame_map` | Map a frame into a VSpace |
| 29 | `fb_frame_unmap` | Unmap a frame |
| 30 | `fb_page_table_map` | Map a page table object into a VSpace |
| 31 | `fb_page_dir_map` | Map a page directory into a VSpace |
| 32 | `fb_page_upper_dir_map` | Map a PUD into a VSpace |
| 33 | `fb_vspace_invalidate_tlb` | Invalidate TLB for a range |
| 34 | `fb_asid_control_make_pool` | Create an ASID pool |
| 35 | `fb_asid_pool_assign` | Assign ASID to VSpace |
| 36 | `fb_irq_control_get` | Create an IRQ handler capability |
| 37 | `fb_irq_handler_set_notification` | Bind IRQ to notification |
| 38 | `fb_irq_handler_ack` | Acknowledge (unmask) an IRQ |
| 39 | `fb_irq_handler_clear` | Unbind IRQ handler |
| 40 | `fb_debug_putchar` | Debug console output (debug builds only) |

### 10.2 Error Codes

| Code | Name | Meaning |
|---|---|---|
| 0 | `FB_OK` | Success |
| 1 | `FB_ERR_INVALID_CAP` | Capability is null, revoked, or wrong type |
| 2 | `FB_ERR_INVALID_ARG` | Argument out of range |
| 3 | `FB_ERR_NO_RIGHTS` | Capability lacks required rights |
| 4 | `FB_ERR_CNODE_FULL` | Destination CNode slot is occupied |
| 5 | `FB_ERR_RANGE` | Insufficient untyped memory |
| 6 | `FB_ERR_ALIGN` | Alignment constraint violated |
| 7 | `FB_ERR_REVOKE_FIRST` | Object has children; revoke before delete |
| 8 | `FB_ERR_ALREADY_MAPPED` | Frame/page-table already mapped elsewhere |
| 9 | `FB_ERR_NOT_MAPPED` | Object is not currently mapped |
| 10 | `FB_ERR_TRUNCATED` | IPC message truncated (buffer too small) |

---

## 11. User-Space Architecture

POSIX semantics are provided by cooperating user-space servers. The kernel knows nothing about files, processes, or sockets.

### 11.1 Core Servers

```
┌──────────────────────────────────────────────────────────────┐
│                    User Applications (EL0)                    │
│                  ┌─────────────────────┐                     │
│                  │  libfb (C library)  │                     │
│                  │  POSIX → IPC shim   │                     │
│                  └────────┬────────────┘                     │
│     ┌─────────────┬───────┼────────┬──────────────┐         │
│     ▼             ▼       ▼        ▼              ▼         │
│ ┌────────┐  ┌─────────┐ ┌──────┐ ┌─────────┐ ┌────────┐   │
│ │  VFS   │  │ Process │ │Memory│ │ Network │ │ Device │   │
│ │ Server │  │ Server  │ │  Mgr │ │  Stack  │ │Servers │   │
│ └────────┘  └─────────┘ └──────┘ └─────────┘ └────────┘   │
│         (all communicate via kernel IPC)                     │
├──────────────────────────────────────────────────────────────┤
│              Fireball Microkernel (EL1)                       │
│  Capabilities │ IPC │ Scheduling │ Memory │ Interrupts       │
└──────────────────────────────────────────────────────────────┘
```

#### 11.1.1 Process Server (`fb_proc`)

Manages the process abstraction that the kernel does not provide:

- **PID allocation** and the `/proc` namespace.
- **`fork()`**: creates a new set of kernel objects (TCB, VSpace, CSpace), copies capabilities, requests the memory manager to COW-map the parent's address space.
- **`exec()`**: loads an ELF binary (via VFS), creates a new VSpace, maps segments.
- **`wait()`/`waitpid()`**: tracks parent-child relationships and exit status.
- **Signal routing**: maintains per-process signal dispositions, delivers signals by modifying thread register state or injecting fault IPC.
- **Process groups and sessions**: for job control and terminal management.

#### 11.1.2 VFS Server (`fb_vfs`)

Provides a unified filesystem namespace:

- Maintains a **mount table** mapping path prefixes to filesystem server endpoints.
- Manages the **global open file table** (file descriptions, not per-process FDs — those are in the C library).
- Routes `open()`, `read()`, `write()`, `stat()`, `readdir()`, `mmap()` to the appropriate filesystem backend.
- Implements **path resolution** including symlinks, `.`, `..`, and mount point traversal.

#### 11.1.3 Memory Manager (`fb_mem`)

The first user-space server started at boot:

- Receives all Untyped capabilities from the initial task.
- Implements a **buddy allocator** over physical memory.
- Handles **page fault IPC** from the kernel for all user-space threads.
- Provides `mmap()`, `munmap()`, `brk()`, and `mprotect()` semantics.
- Implements **copy-on-write** for `fork()`.
- Manages shared memory (`shm_open()`/`mmap(MAP_SHARED)`).

#### 11.1.4 Network Stack (`fb_net`)

- Full TCP/IP stack (based on lwIP, smoltcp, or a purpose-built implementation).
- Exposes socket operations via IPC protocol messages.
- Network device drivers are separate servers that communicate with `fb_net` via shared-memory ring buffers.

#### 11.1.5 Device Servers

Each hardware device is managed by a dedicated server holding:

- Frame capabilities for the device's MMIO registers.
- An IRQ handler capability bound to a Notification.
- Optionally, an IOSpace capability for SMMU-managed DMA buffers.

### 11.2 IPC Protocol Convention

All POSIX-layer servers use a common IPC message protocol:

```
MR0 (label field): Protocol operation code
MR1: File descriptor / resource handle / flags
MR2: Offset or address
MR3: Length or auxiliary data

For operations requiring large data (read/write):
  - Small (≤ 448 bytes): inline in IPC buffer (MR4–MR59)
  - Large: shared memory buffer + offset/length in MR2/MR3
```

**Operation code ranges:**

| Range | Server |
|---|---|
| `0x0000–0x00FF` | Process server |
| `0x0100–0x01FF` | VFS server |
| `0x0200–0x02FF` | Memory manager |
| `0x0300–0x03FF` | Network stack |
| `0x0400–0x04FF` | Device manager |
| `0x1000–0xFFFF` | Application-defined |

---

## 12. POSIX Compliance Layer

### 12.1 libfb — The C Library

`libfb` is a capability-aware C library implementing POSIX.1-2017 interfaces. It translates standard C/POSIX calls into IPC messages to the appropriate server.

#### 12.1.1 File Descriptor Management

The C library maintains a per-process **FD table** in user space:

```c
struct fd_entry {
    fb_cap_t    server_ep;       // Endpoint capability to the managing server
    uint64_t    server_cookie;   // Server-side open file identifier
    uint32_t    flags;           // O_CLOEXEC, O_NONBLOCK, etc.
    uint16_t    ref_count;       // For dup()/fork()
    uint16_t    type;            // FD_TYPE_FILE, FD_TYPE_SOCKET, FD_TYPE_PIPE, ...
};
```

- `open(path, flags)` → IPC to VFS server → returns `(server_ep, server_cookie)` → allocate local FD.
- `read(fd, buf, count)` → look up `fd_entry` → IPC `READ(server_cookie, count)` to `server_ep` → copy data from IPC buffer to `buf`.
- `close(fd)` → IPC `CLOSE(server_cookie)` → free local FD entry.
- `dup2(old, new)` → duplicate `fd_entry` locally.

#### 12.1.2 POSIX Interface Coverage

| Category | Interfaces | Implementation |
|---|---|---|
| **File I/O** | `open`, `close`, `read`, `write`, `lseek`, `pread`, `pwrite`, `readv`, `writev` | VFS IPC |
| **File metadata** | `stat`, `fstat`, `lstat`, `chmod`, `chown`, `utimes`, `access` | VFS IPC |
| **Directories** | `mkdir`, `rmdir`, `opendir`, `readdir`, `closedir`, `getcwd`, `chdir` | VFS IPC + libfb CWD tracking |
| **Links** | `link`, `unlink`, `symlink`, `readlink`, `rename` | VFS IPC |
| **Process** | `fork`, `exec`, `_exit`, `wait`, `waitpid`, `getpid`, `getppid` | Process server IPC |
| **Signals** | `kill`, `sigaction`, `sigprocmask`, `sigsuspend`, `sigqueue` | Process server IPC |
| **Threads** | `pthread_create`, `pthread_join`, `pthread_exit`, `pthread_detach` | Kernel TCB operations + libfb |
| **Synchronization** | `pthread_mutex_*`, `pthread_cond_*`, `pthread_rwlock_*`, `sem_*`, `pthread_barrier_*` | Futex-like: user-space fast path + kernel `fb_wait`/`fb_signal` slow path |
| **Memory** | `mmap`, `munmap`, `mprotect`, `brk`, `sbrk`, `shm_open`, `shm_unlink` | Memory manager IPC |
| **I/O multiplexing** | `select`, `poll`, `epoll_create`, `epoll_ctl`, `epoll_wait` | VFS + Notification aggregation |
| **Sockets** | `socket`, `bind`, `listen`, `accept`, `connect`, `send`, `recv`, `sendto`, `recvfrom` | Network stack IPC |
| **Pipes** | `pipe`, `pipe2`, `mkfifo` | Pipe server IPC (or in-process for fast pipes) |
| **Time** | `clock_gettime`, `clock_nanosleep`, `nanosleep`, `timer_create`, `timer_settime` | Kernel timer + user-space timer server |
| **Terminal** | `tcgetattr`, `tcsetattr`, `isatty`, `ttyname` | Terminal server IPC |

### 12.2 `fork()` Implementation

`fork()` is a multi-server coordinated operation:

1. **libfb** sends `FORK` request to the process server.
2. **Process server** allocates a new PID and creates kernel objects:
   - New TCB, CSpace (CNode), VSpace via `fb_untyped_retype`.
   - Configures the TCB with `fb_tcb_configure`.
3. **Process server** requests the memory manager to clone the parent's address space:
   - Memory manager duplicates page table structure.
   - All writable frames are marked **read-only** in both parent and child (COW).
   - Frame capabilities are copied with read-only rights to the child.
4. **Process server** copies the parent's CSpace entries needed by the child.
5. **Process server** copies the parent's register state into the child TCB (`fb_tcb_set_registers`), with the return value register (`x0`) set to 0 for the child.
6. **Process server** resumes the child with `fb_tcb_resume`.
7. **libfb** receives the reply: child PID in the parent, 0 in the child.

On subsequent writes (COW faults), the memory manager allocates a new frame, copies the content, and remaps the faulting address to the new frame with write permission.

### 12.3 `exec()` Implementation

1. **libfb** sends `EXEC(path, argv, envp)` to the process server.
2. **Process server** asks the VFS to open and read the ELF binary.
3. **Process server** requests the memory manager to:
   - Create a new VSpace.
   - Map ELF PT_LOAD segments (text as RX, data as RW).
   - Allocate stack and map it RW.
   - Set up auxiliary vector (AT_PHDR, AT_ENTRY, AT_BASE, etc.).
4. **Process server** destroys the old VSpace (revokes old frame and page-table capabilities).
5. **Process server** updates the TCB's VSpace, CSpace, sets registers (entry point, stack pointer), and resumes.
6. `O_CLOEXEC` file descriptors are closed by the C library during exec setup.

### 12.4 Signal Delivery

Signals are a process-server-managed abstraction:

1. `kill(pid, sig)` → IPC to process server.
2. Process server checks permissions (capability-based: the sender must hold a capability to signal the target process group).
3. Process server selects target thread (any thread not blocking the signal, or the designated signal thread).
4. If the target is blocked in IPC: process server injects a **fault-like wakeup** — the kernel supports a `fb_tcb_inject_fault` operation that wakes a thread from `fb_recv` and delivers a synthetic fault message.
5. Signal handlers execute on the user stack via a trampoline. The process server modifies the target's saved register state to point to the signal trampoline, which calls the handler and then invokes `sigreturn()` to restore the original context.

---

## 13. Security Model

### 13.1 Capability Confinement

The capability system enforces the **principle of least privilege**:

- A newly created process receives only the capabilities explicitly granted by its parent.
- No process can fabricate capabilities — they are kernel-internal and addressed by CSpace index.
- The kernel validates every capability on every system call; there is no cached authorization.
- The Grant right controls capability propagation: without `FB_RIGHT_GRANT` on an endpoint, a thread cannot send capabilities through it.

### 13.2 Authority Hierarchy

```
Root Task (receives all Untypeds, IRQControl, ASIDControl at boot)
  │
  ├── Memory Manager (receives Untyped caps for RAM)
  │
  ├── Process Server (receives Untyped caps for kernel object creation)
  │     ├── User process A (receives minimal caps: server EPs, own memory)
  │     ├── User process B
  │     └── ...
  │
  ├── VFS Server (receives Untyped + device driver EPs)
  │
  ├── Device Servers (receive MMIO Frame caps + IRQHandler caps)
  │
  └── Network Stack (receives NIC device server EP)
```

### 13.3 Sandboxing

A process can be sandboxed by restricting the capabilities it holds:

- **No filesystem access**: don't grant VFS endpoint capability.
- **Read-only filesystem**: grant VFS endpoint with `FB_RIGHT_READ` only.
- **No network**: don't grant network stack endpoint.
- **Restricted memory**: grant a limited sub-Untyped, capping total memory consumption.
- **No device access**: don't grant any device MMIO or IRQ capabilities.
- **No subprocess creation**: don't grant process server endpoint (or grant it with restricted badge).

### 13.4 ARM Hardware Security Features

| Feature | Usage in Fireball |
|---|---|
| **PAN** (Privileged Access Never) | Enabled. Kernel cannot access user memory unless explicitly using `LDTR`/`STTR` instructions during IPC buffer access. Prevents confused-deputy attacks in the kernel. |
| **PAC** (Pointer Authentication) | Kernel compiled with PAC. Return addresses and function pointers signed with `PACIA`/`AUTIA`. Per-process keys stored in TCB, context-switched. |
| **MTE** (Memory Tagging Extension) | Optional. Kernel heap allocations tagged for use-after-free and overflow detection. User-space MTE configurable per-process via process server. |
| **WXN** (Write-XOR-Execute) | Enabled in `SCTLR_EL1`. No memory region is simultaneously writable and executable in kernel space. |
| **SMMU** (System MMU) | IOSpace capabilities configure per-device SMMU contexts. Device DMA is restricted to explicitly granted physical frame regions. |
| **KASLR** | Kernel image loaded at a randomized offset within its virtual range. |

---

## 14. Boot Sequence

### 14.1 Early Boot (EL2 → EL1)

1. **Firmware** (e.g., U-Boot, UEFI) loads the kernel image and device tree blob into RAM.
2. Kernel entry at EL2 (or EL1 if firmware already dropped down).
3. If at EL2: configure `HCR_EL2` to pass through interrupts and traps, then `ERET` to EL1.
4. Set `VBAR_EL1` to the exception vector table.
5. Configure `SCTLR_EL1`: enable MMU, caches, PAN, WXN, stack alignment check.
6. Set up initial page tables in `TTBR0_EL1` (identity map for boot) and `TTBR1_EL1` (kernel map).
7. Enable MMU, jump to kernel virtual address.
8. Initialize BSS, kernel stack, per-CPU data structures.

### 14.2 Kernel Initialization

1. Parse device tree blob (DTB) to discover:
   - Physical memory regions.
   - GIC distributor/redistributor addresses.
   - Serial console for debug output.
   - Other platform devices.
2. Initialize the GICv3 distributor and per-CPU redistributor.
3. Initialize the ARM Generic Timer.
4. Create Untyped capabilities for all free physical memory regions.
5. Create device Untyped capabilities for all MMIO regions.
6. Create the initial task:
   - Allocate a TCB, CSpace (CNode), VSpace, IPC buffer frame, and SchedContext from reserved boot memory.
   - Place all Untyped capabilities, `IRQControl`, and `ASIDControl` into the initial task's CSpace.
   - Load the initial task ELF image (linked into the kernel image or loaded from a boot module).
   - Set the initial task's registers (entry point, stack pointer).
7. Start the scheduler. The initial task is the only runnable thread.

### 14.3 Initial Task → System Servers

The initial task (`fb_init`) is a user-space program that bootstraps the OS:

1. Inspect the boot info structure (a data page mapped by the kernel containing CSpace layout, Untyped list, and platform info).
2. Start the **memory manager** first: allocate kernel objects (TCB, CSpace, VSpace, EP) from initial Untypeds, delegate most Untypeds to it.
3. Start the **process server**: delegate kernel object creation Untypeds and provide the memory manager endpoint.
4. Start the **VFS server**, **device servers**, and **network stack** via the process server.
5. Start `/sbin/init` (the POSIX init process).
6. `fb_init` exits (or becomes a minimal watchdog).

---

## Appendices

### A. Kernel Object Sizes Summary (AArch64)

| Object | Size Bits | Size |
|---|---|---|
| Endpoint | 6 | 64 B |
| Notification | 6 | 64 B |
| Reply | 6 | 64 B |
| TCB | 11 | 2 KiB |
| CNode slot | 5 | 32 B |
| VSpace / PUD / PD / PT | 12 | 4 KiB |
| Frame (small) | 12 | 4 KiB |
| Frame (large) | 21 | 2 MiB |
| Frame (huge) | 30 | 1 GiB |
| SchedContext | ≥ 6 | ≥ 64 B |

### B. Exception Syndrome (ESR_EL1) Classes Used by Kernel

| EC Value | Exception Class | Kernel Action |
|---|---|---|
| `0x15` | SVC from AArch64 | Syscall dispatch |
| `0x20` | Instruction abort from EL0 | Fault IPC to handler |
| `0x24` | Data abort from EL0 | Fault IPC to handler |
| `0x07` | SVE/SIMD/FP access trap | Lazy context restore |
| `0x18` | MSR/MRS trap | Emulate or reject |
| `0x21` | Instruction abort from EL1 | Kernel panic |
| `0x25` | Data abort from EL1 | Kernel panic |

### C. IPC Buffer Layout

The IPC buffer is a 4 KiB page mapped into each thread's address space at a thread-specific virtual address:

```
Offset  Field                    Size
0x000   tag (MessageInfo)        8 bytes
0x008   msg[0..119]              960 bytes (120 × 8B)
0x3C8   userData                 8 bytes
0x3D0   caps_or_badges[0..2]     24 bytes (3 × 8B)
0x3E8   receiveCNode             8 bytes
0x3F0   receiveIndex             8 bytes
0x3F8   receiveDepth             8 bytes
```

### D. Glossary

| Term | Definition |
|---|---|
| **Capability** | An unforgeable kernel-managed token granting access to a specific object with specific rights |
| **CNode** | A table of capability slots; forms the nodes of a thread's capability space |
| **CSpace** | The tree of CNodes rooted at a thread's CSpace root; the complete set of capabilities accessible to a thread |
| **CDT** | Capability Derivation Tree; tracks parent–child relationships for revocation |
| **Untyped** | A capability representing raw physical memory not yet assigned to any kernel object type |
| **Retype** | The operation of converting Untyped memory into a typed kernel object |
| **Endpoint** | A synchronous IPC rendezvous point |
| **Notification** | An asynchronous signaling word supporting OR-based signal accumulation |
| **VSpace** | A virtual address space, represented by a top-level page table capability |
| **Badge** | An integer stamped onto a capability via Mint; delivered to the receiver on IPC |
| **SchedContext** | A time budget object for MCS scheduling |
| **Fast path** | Optimized kernel IPC path for register-only call/reply-recv patterns |
| **MR** | Message register; a word-sized slot in an IPC message |
| **ASID** | Address Space Identifier; tags TLB entries to avoid flushing on context switch |
| **IOSpace** | SMMU context capability for device DMA isolation |

---

*End of specification.*
