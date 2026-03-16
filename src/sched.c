/*
 * sched.c - Task Scheduler
 *
 * Fireball OS - AArch64 Microkernel
 *
 * Simple preemptive round-robin scheduler with priority support.
 * Each CPU has an idle task (tasks[0..MAX_CPUS-1]).
 * User tasks start from index MAX_CPUS.
 *
 * Timer interrupt calls schedule() to preempt running tasks
 * when their time slice expires.
 */

#include "kernel.h"

/* ================================================================
 * Global scheduler state
 * ================================================================ */

/* Task table */
struct task tasks[MAX_TASKS];

/* Per-CPU: index into tasks[] for the currently running task (-1 = none) */
volatile int current_task[MAX_CPUS];

/* Set to 1 once sched_init() completes; schedule() is a no-op before this */
volatile int sched_ready = 0;

/* Scheduler lock protects the task table and current_task array */
static spinlock_t sched_lock = SPINLOCK_INIT;

/* Tick rate (must match timer.c TICK_HZ) */
#define TICK_HZ 100

/* ================================================================
 * Forward declarations
 * ================================================================ */
static void task_entry_trampoline(void);

/* ================================================================
 * sched_init - Initialize the scheduler and create idle tasks
 * Called once from BSP.
 * ================================================================ */
void sched_init(void) {
    memset(tasks, 0, sizeof(tasks));

    for (int i = 0; i < MAX_CPUS; i++)
        current_task[i] = -1;

    /* Create idle tasks for each CPU (tasks 0..MAX_CPUS-1) */
    for (int i = 0; i < MAX_CPUS; i++) {
        tasks[i].id = i;
        tasks[i].state = TASK_RUNNING;
        tasks[i].priority = 0;  /* lowest priority */
        tasks[i].cpu = i;
        tasks[i].ticks_left = TICKS_PER_SLICE;
        tasks[i].entry = NULL;
        tasks[i].arg = NULL;
        tasks[i].stack_base = 0;
        tasks[i].stack_size = 0;
        tasks[i].wake_tick = 0;
        tasks[i].window = NULL;
        snprintf(tasks[i].name, sizeof(tasks[i].name), "idle/%d", i);
        current_task[i] = i;
    }

    sched_ready = 1;
}

/* ================================================================
 * task_entry_trampoline - Wrapper that calls a task's entry function
 * When a new task is context-switched to for the first time,
 * execution begins here (set as the initial LR).
 * ================================================================ */
static void task_entry_trampoline(void) {
    struct task *t = get_current_task();
    if (t && t->entry) {
        t->entry(t->arg);
    }
    task_exit();
}

/* ================================================================
 * task_create - Create a new task
 *
 * Returns the task ID (slot index) on success, or -1 on failure.
 * The task is created in TASK_READY state and will be scheduled
 * by the next call to schedule().
 * ================================================================ */
int task_create(const char *name, void (*entry)(void *), void *arg,
                int priority)
{
    spin_lock(&sched_lock);

    /* Find a free slot (skip idle task slots 0..MAX_CPUS-1) */
    int slot = -1;
    for (int i = MAX_CPUS; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED || tasks[i].state == TASK_DEAD) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        spin_unlock(&sched_lock);
        return -1;
    }

    struct task *t = &tasks[slot];
    memset(t, 0, sizeof(*t));

    t->id = slot;
    t->state = TASK_READY;
    t->priority = priority;
    t->cpu = -1;    /* not assigned to any CPU yet */
    t->ticks_left = TICKS_PER_SLICE;
    t->entry = entry;
    t->arg = arg;
    t->wake_tick = 0;
    t->window = NULL;
    strncpy(t->name, name, sizeof(t->name) - 1);
    t->name[sizeof(t->name) - 1] = '\0';

    /* Allocate kernel stack from PMM */
    uint64_t stack_pages = STACK_SIZE / PAGE_SIZE;
    uint64_t stack_base = pmm_alloc_pages(stack_pages);
    if (!stack_base) {
        t->state = TASK_UNUSED;
        spin_unlock(&sched_lock);
        return -1;
    }
    t->stack_base = stack_base;
    t->stack_size = STACK_SIZE;

    /* Set up initial CPU context so that when we switch_context() to this
     * task, it begins execution at task_entry_trampoline.
     *
     * The context stores callee-saved registers (x19-x28), fp, lr, sp.
     * On the first context switch, switch_context() will restore these
     * values and then execute `ret`, which jumps to the stored lr. */
    uint64_t sp = stack_base + STACK_SIZE;  /* stack grows down */
    sp &= ~0xFULL;                          /* 16-byte align */

    t->context.sp = sp;
    t->context.lr = (uint64_t)task_entry_trampoline;
    t->context.fp = 0;
    /* x19-x28 are zeroed by the memset above */

    spin_unlock(&sched_lock);
    return slot;
}

/* ================================================================
 * schedule - Pick the next task to run on the current CPU
 *
 * Called from:
 *   - Timer interrupt handler (preemption)
 *   - task_yield() (voluntary)
 *   - task_sleep_ms() (blocking)
 *   - task_exit() (termination)
 *
 * If the current task still has time remaining and is TASK_RUNNING,
 * it continues. Otherwise, the highest-priority TASK_READY task
 * is selected. If no ready tasks exist, the CPU's idle task runs.
 * ================================================================ */
void schedule(void) {
    if (!sched_ready)
        return;

    int cpu = get_cpu_id();
    spin_lock(&sched_lock);

    int cur = current_task[cpu];

    /* Wake tasks whose sleep timer has expired (must happen before
     * the timeslice check, otherwise sleeping tasks stay blocked) */
    uint64_t now = timer_get_ticks();
    for (int i = MAX_CPUS; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_BLOCKED &&
            tasks[i].wake_tick != 0 &&
            tasks[i].wake_tick <= now) {
            tasks[i].state = TASK_READY;
            tasks[i].wake_tick = 0;
        }
    }

    /* Decrement time slice for the current task */
    if (cur >= 0 && tasks[cur].state == TASK_RUNNING) {
        tasks[cur].ticks_left--;
        if (tasks[cur].ticks_left > 0) {
            /* Check if a higher-priority task is ready (preemption) */
            int preempt = 0;
            for (int i = MAX_CPUS; i < MAX_TASKS; i++) {
                if (tasks[i].state == TASK_READY &&
                    tasks[i].priority > tasks[cur].priority) {
                    preempt = 1;
                    break;
                }
            }
            if (!preempt) {
                spin_unlock(&sched_lock);
                return;
            }
        }
        /* Time slice expired or preempted by higher priority */
        tasks[cur].state = TASK_READY;
        tasks[cur].ticks_left = TICKS_PER_SLICE;
    }

    /* Find the highest-priority ready task */
    int next = -1;
    int best_prio = -1;

    for (int i = MAX_CPUS; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_READY && tasks[i].priority > best_prio) {
            next = i;
            best_prio = tasks[i].priority;
        }
    }

    if (next < 0) {
        /* No ready tasks: run the idle task for this CPU */
        if (cur >= 0 && tasks[cur].state != TASK_DEAD &&
            tasks[cur].state != TASK_BLOCKED) {
            tasks[cur].state = TASK_RUNNING;
        }
        next = cpu;  /* idle task index == cpu id */
        if (cur == next) {
            spin_unlock(&sched_lock);
            return;
        }
    }

    /* If the same task is selected, just mark it running again */
    if (next == cur) {
        tasks[cur].state = TASK_RUNNING;
        spin_unlock(&sched_lock);
        return;
    }

    /* Context switch: cur -> next */
    tasks[next].state = TASK_RUNNING;
    tasks[next].cpu = cpu;
    current_task[cpu] = next;

    struct cpu_context *old_ctx = (cur >= 0) ? &tasks[cur].context : NULL;
    struct cpu_context *new_ctx = &tasks[next].context;

    spin_unlock(&sched_lock);

    if (old_ctx) {
        switch_context(old_ctx, new_ctx);
    }
}

/* ================================================================
 * task_exit - Terminate the current task
 * Marks the task as TASK_DEAD and calls schedule() to switch away.
 * ================================================================ */
void task_exit(void) {
    int cpu = get_cpu_id();

    spin_lock(&sched_lock);
    int cur = current_task[cpu];
    if (cur >= MAX_CPUS) {
        tasks[cur].state = TASK_DEAD;
        /* Note: stack memory is not freed here; a reaper could reclaim it */
    }
    spin_unlock(&sched_lock);

    schedule();

    /* Should never reach here, but just in case */
    while (1)
        wfi();
}

/* ================================================================
 * task_sleep_ms - Put the current task to sleep for `ms` milliseconds
 * Sets wake_tick and marks the task as TASK_BLOCKED, then reschedules.
 * ================================================================ */
void task_sleep_ms(uint32_t ms) {
    int cpu = get_cpu_id();
    int cur = current_task[cpu];
    if (cur < 0)
        return;

    spin_lock(&sched_lock);
    tasks[cur].state = TASK_BLOCKED;
    tasks[cur].wake_tick = timer_get_ticks() + (uint64_t)ms * TICK_HZ / 1000;
    /* Ensure wake_tick is never 0 (0 means "not sleeping") */
    if (tasks[cur].wake_tick == 0)
        tasks[cur].wake_tick = 1;
    spin_unlock(&sched_lock);

    schedule();
}

/* ================================================================
 * task_yield - Voluntarily give up the CPU
 * Resets the time slice to 0 so schedule() picks a new task.
 * ================================================================ */
void task_yield(void) {
    int cpu = get_cpu_id();
    int cur = current_task[cpu];
    if (cur >= 0) {
        spin_lock(&sched_lock);
        tasks[cur].ticks_left = 0;
        spin_unlock(&sched_lock);
    }
    schedule();
}

/* ================================================================
 * get_current_task - Return a pointer to the current CPU's task
 * ================================================================ */
struct task *get_current_task(void) {
    int cpu = get_cpu_id();
    int cur = current_task[cpu];
    if (cur < 0)
        return NULL;
    return &tasks[cur];
}
