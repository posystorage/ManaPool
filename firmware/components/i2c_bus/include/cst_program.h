#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 0x0000..0x3BFF is APP. The final 1 KiB is compared, never targeted. */
enum
{
    CST_CODE_BYTES = 16384,
    CST_PROGRAM_CHECKSUM = 0xF4B1,
    CST_PROGRAM_PAGE_BYTES = 512,
    CST_PROGRAM_PAGES = 30,
    CST_PROGRAM_APP_BYTES = CST_PROGRAM_PAGES * CST_PROGRAM_PAGE_BYTES
};

enum
{
    CST_PROGRAM_OK = 0,
    CST_PROGRAM_ERR_INPUT = -1,
    CST_PROGRAM_ERR_BUS = -2,
    CST_PROGRAM_ERR_STATUS = -3,
    CST_PROGRAM_ERR_ECHO = -4,
    CST_PROGRAM_ERR_TIMEOUT = -5,
    CST_PROGRAM_ERR_CHECKSUM = -6
};

enum
{
    CST_PROGRAM_VALIDATE = 0,
    CST_PROGRAM_ENTER = 1,
    CST_PROGRAM_HANDSHAKE = 2,
    CST_PROGRAM_SELECT = 3,
    CST_PROGRAM_TARGET_CHECK = 4,
    CST_PROGRAM_STAGE_DATA = 5,
    CST_PROGRAM_DATA_CHECK = 6,
    CST_PROGRAM_TARGET_RECHECK = 7,
    CST_PROGRAM_READY = 8,
    CST_PROGRAM_COMMIT = 9,
    CST_PROGRAM_WAIT_PAGE = 10,
    CST_PROGRAM_CLEAR_CHECK = 11,
    CST_PROGRAM_SUM_READY = 12,
    CST_PROGRAM_SUM_REQUEST = 13,
    CST_PROGRAM_SUM_WAIT = 14,
    CST_PROGRAM_SUM_READ = 15,
    CST_PROGRAM_DONE = 16
};

typedef struct
{
    unsigned stage;
    unsigned page;       /* Zero-based current/last page. */
    unsigned pages_done; /* 55 then 00, before end-to-end verification. */
    int bus_rc;
    uint8_t status;      /* Most recent status sample, FF on failed read. */
    uint16_t checksum;   /* A008/A009, meaningful after a successful read. */
    bool commit_sent;    /* At least one EE attempted, even on a bus fault. */
} cst_program_result_t;

/* Structural check of the upgrade target, independent of its SHA-256. */
int cst_program_validate(const uint8_t *app, size_t length, uint16_t expected);
