#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <time.h>
#include "file_ops.h"
#include "os_dirwalk.h"

typedef struct {
    char name[OS_DIR_NAME_MAX];
    long size;
    time_t mtime;
    bool directory, selected;
} files_entry_t;
typedef enum {
    FILES_SCAN,
    FILES_TEXT,
    FILES_OPERATION,
    FILES_JOB_COUNT
} files_job_kind_t;
typedef enum {
    FILES_COPY,
    FILES_MOVE,
    FILES_DELETE,
    FILES_RENAME,
    FILES_MKDIR
} files_operation_t;
typedef struct {
    files_job_kind_t kind;
    files_operation_t operation;
    unsigned epoch;
    char path[FILE_OPS_PATH_MAX];
    char destination[FILE_OPS_PATH_MAX];
    char (*sources)[FILE_OPS_PATH_MAX];
    int count;
} files_job_t;
typedef struct {
    unsigned epoch;
    int error, count, capacity, completed;
    files_entry_t *entries;
    char *text;
    bool binary, truncated;
    char path[FILE_OPS_PATH_MAX];
} files_result_t;

bool files_worker_init(void);
/* Submission takes ownership, including on failure. UI task only. */
bool files_worker_submit(files_job_t *job);
bool files_worker_take(files_job_kind_t kind, files_result_t *out);
void files_worker_clear(files_result_t *result);
void files_worker_cancel_all(void);
void files_worker_cancel_operation(void);
size_t files_worker_bytes(void);
int files_worker_completed(void);
