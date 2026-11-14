/**
 * @file io.h
 * @brief Внутреннее состояние ввода-вывода процесса, общее для библиотеки IPC
 *        (ipc.c) и драйвера PA1 (pa1.c).
 *
 * Этот заголовок НЕ входит в исходный архив и может свободно изменяться
 * студентом. Он описывает, как отдельный процесс хранит дескрипторы каналов,
 * через которые он взаимодействует с остальной полносвязной системой.
 *
 * Раскладка:
 *   read_fd[receiver][sender]  - дескриптор, по которому <receiver> читает
 *                                сообщения, отправленные процессом <sender>
 *   write_fd[sender][receiver] - дескриптор, по которому <sender> пишет
 *                                сообщения, адресованные процессу <receiver>
 */

#ifndef __IFMO_DISTRIBUTED_CLASS_IO__H
#define __IFMO_DISTRIBUTED_CLASS_IO__H

#include "ipc.h"

#include <sys/types.h>

typedef struct {
    local_id id;                            ///< локальный id процесса (0 = родитель)
    int      process_cnt;                   ///< общее число процессов (N)
    int      read_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    int      write_fd[MAX_PROCESS_ID + 1][MAX_PROCESS_ID + 1];
    local_id last_from;                     ///< последний отправитель для receive_any()
    pid_t    child_pids[MAX_PROCESS_ID + 1];
} io_t;

#endif // __IFMO_DISTRIBUTED_CLASS_IO__H
