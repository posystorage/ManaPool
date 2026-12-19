#pragma once
#include "cst_program.h"

/* The transport object stays inside this component. */
typedef struct
{
    void *ctx;
    /* Fixed 0x6A. nrx>0 means write index + repeated START + read.
     * Return 0 only for a complete transfer. Maximum ntx=514, nrx=512. */
    int (*xfer)(void *ctx, const uint8_t *tx, size_t ntx, uint8_t *rx, size_t nrx);
    void (*delay_ms)(void *ctx, uint32_t ms);
} cst_program_io_t;

int cst_program_app(const cst_program_io_t *io, const uint8_t *app, size_t length,
                    cst_program_result_t *r);
