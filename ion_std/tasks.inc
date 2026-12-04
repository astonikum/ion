#ifdef _WIN32
static SRWLOCK task_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE task_changed = CONDITION_VARIABLE_INIT;
static void lock_tasks(void) { AcquireSRWLockExclusive(&task_lock); }
static void unlock_tasks(void) { ReleaseSRWLockExclusive(&task_lock); }
static void wait_tasks(void) {
    if (!SleepConditionVariableSRW(&task_changed, &task_lock, INFINITE, 0)) abort();
}
static void notify_tasks(void) { WakeAllConditionVariable(&task_changed); }
#else
static pthread_mutex_t task_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t task_changed = PTHREAD_COND_INITIALIZER;
static void lock_tasks(void) { if (pthread_mutex_lock(&task_lock)) abort(); }
static void unlock_tasks(void) { if (pthread_mutex_unlock(&task_lock)) abort(); }
static void wait_tasks(void) { if (pthread_cond_wait(&task_changed, &task_lock)) abort(); }
static void notify_tasks(void) { if (pthread_cond_broadcast(&task_changed)) abort(); }
#endif

typedef struct {
    Object object;
    void (*run)(void *, void *);
    void (*drop_result)(void *);
    void *captures, *result;
    int done;
} Task;

static size_t active_tasks;

static void drop_task(void *ptr) {
    Task *task = ptr;
    if (task->drop_result) task->drop_result(task->result);
    free(task->result);
}

void *ion_task_new(uint64_t captures_size, uint64_t result_size, void (*run)(void *, void *),
                   void (*drop_result)(void *)) {
    Task *task = ion_object_new(sizeof *task, drop_task);
    task->run = run;
    task->drop_result = drop_result;
    task->captures = allocate(captures_size ? captures_size : 1);
    task->result = allocate(result_size ? result_size : 1);
    return task;
}

void *ion_task_captures(Task *task) { return task->captures; }

#ifdef _WIN32
static unsigned __stdcall run_task(void *ptr) {
#else
static void *run_task(void *ptr) {
#endif
    Task *task = ptr;
    task->run(task->captures, task->result);
    free(task->captures);
    ion_reset(NULL);
    lock_tasks();
    task->done = 1;
    unlock_tasks();
    release(task);
    lock_tasks();
    --active_tasks;
    notify_tasks();
    unlock_tasks();
    return 0;
}

void ion_task_start(Task *task) {
    ++task->object.header.refs;
    lock_tasks();
    ++active_tasks;
    unlock_tasks();
#ifdef _WIN32
    uintptr_t thread = _beginthreadex(NULL, 0, run_task, task, 0, NULL);
    if (!thread) abort();
    CloseHandle((HANDLE)thread);
#else
    pthread_t thread;
    if (pthread_create(&thread, NULL, run_task, task) || pthread_detach(thread)) abort();
#endif
}

void *ion_task_await(Task *task) {
    lock_tasks();
    while (!task->done) wait_tasks();
    unlock_tasks();
    return task->result;
}

void ion_task_drain(void) {
    lock_tasks();
    while (active_tasks) wait_tasks();
    unlock_tasks();
}
