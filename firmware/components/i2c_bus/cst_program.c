/* CST836U, chip 0013, module 01, project 01. Normal 0x6A Boot only.
 * Fixed page addresses, no Boot writes, chip erase, retry or automatic rollback.
 * Based on CST78XX Driver V2.3 pp. 3-6 and the board's Boot. Reading A005
 * clears 55. The same 55 can appear for a non-programming exit, so verify
 * the staging buffer, Boot checksum, and independently read back CODE. */
#include "cst_program_io.h"
#include <string.h>

_Static_assert(CST_PROGRAM_APP_BYTES == 0x3C00, "CST836U Boot boundary");
_Static_assert(CST_PROGRAM_PAGE_BYTES == 512, "CST836U page size");

int cst_program_validate(const uint8_t *app, size_t length, uint16_t expected)
{
    if (app == NULL || length != CST_PROGRAM_APP_BYTES)
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    if (app[0] != 0x02 || app[1] != 0x04 || app[2] != 0xD0 ||
        app[0x3BF8] != 0x13 || app[0x3BF9] != 0 ||
        app[0x3BFA] != 1 || app[0x3BFB] != 1 || app[0x3BFD] != 0)
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    if (app[0x3BFC] != 0x16 || expected != CST_PROGRAM_CHECKSUM)
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    uint16_t calculated = 0x55;
    for (size_t i = 0; i < CST_PROGRAM_APP_BYTES - 2; ++i)
    {
        uint16_t sum = (uint16_t)(calculated + app[i]);
        calculated = (uint16_t)((sum << 1) | (sum >> 15));
    }
    uint16_t stored = (uint16_t)(app[0x3BFE] | (app[0x3BFF] << 8));
    if (stored != expected || calculated != expected)
    {
        return CST_PROGRAM_ERR_CHECKSUM;
    }
    return CST_PROGRAM_OK;
}

static int cst_program_flag(const cst_program_io_t *io, cst_program_result_t *r,
                            uint8_t reg, uint8_t wanted, unsigned attempts)
{
    const uint8_t tx[] = {0xA0, reg};
    for (unsigned n = 0; n < attempts; ++n)
    {
        uint8_t status = 0xFF;
        r->status = 0xFF;
        int flag_rc = io->xfer(io->ctx, tx, sizeof(tx), &status, 1);
        if (flag_rc != 0)
        {
            r->bus_rc = flag_rc;
            return CST_PROGRAM_ERR_BUS;
        }
        r->status = status;
        if (status == wanted)
        {
            return CST_PROGRAM_OK;
        }
        /* 00 is busy. A000=02 is an explicit Boot checksum failure. */
        if (reg == 0x00 && wanted == 1 && status == 2)
        {
            return CST_PROGRAM_ERR_CHECKSUM;
        }
        if (status != 0 || attempts == 1)
        {
            return CST_PROGRAM_ERR_STATUS;
        }
        if (n + 1 < attempts)
        {
            io->delay_ms(io->ctx, 10);
        }
    }
    return CST_PROGRAM_ERR_TIMEOUT;
}

static int cst_program_echo(const cst_program_io_t *io, cst_program_result_t *r,
                            uint8_t reg, const uint8_t *expected, size_t count)
{
    if (!((reg == 0x14 && count == 2) || (reg == 0x18 && count == CST_PROGRAM_PAGE_BYTES)))
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    const uint8_t index[] = {0xA0, reg};
    uint8_t echo[CST_PROGRAM_PAGE_BYTES];
    for (size_t i = 0; i < count; ++i)
    {
        echo[i] = (uint8_t)~expected[i];
    }
    int echo_rc = io->xfer(io->ctx, index, sizeof(index), echo, count);
    if (echo_rc != 0)
    {
        r->bus_rc = echo_rc;
        return CST_PROGRAM_ERR_BUS;
    }
    int difference = memcmp(echo, expected, count);
    if (difference != 0)
    {
        return CST_PROGRAM_ERR_ECHO;
    }
    return CST_PROGRAM_OK;
}

int cst_program_app(const cst_program_io_t *io, const uint8_t *app, size_t length,
                    cst_program_result_t *r)
{
    const uint16_t expected = CST_PROGRAM_CHECKSUM;
    if (r == NULL)
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    *r = (cst_program_result_t){0};
    if (io == NULL || io->xfer == NULL || io->delay_ms == NULL)
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    int rc = cst_program_validate(app, length, expected);
    if (rc != CST_PROGRAM_OK)
    {
        return rc;
    }

    r->stage = CST_PROGRAM_ENTER;
    const uint8_t enter[] = {0xA0, 0x01, 0xAA};
    int enter_rc = io->xfer(io->ctx, enter, sizeof(enter), NULL, 0);
    if (enter_rc != 0)
    {
        r->bus_rc = enter_rc;
        return CST_PROGRAM_ERR_BUS;
    }
    io->delay_ms(io->ctx, 2);
    r->stage = CST_PROGRAM_HANDSHAKE;
    rc = cst_program_flag(io, r, 0x03, 0x55, 1);
    if (rc != CST_PROGRAM_OK)
    {
        return rc;
    }

    for (unsigned page = 0; page < CST_PROGRAM_PAGES; ++page)
    {
        r->page = page;
        unsigned offset = page * CST_PROGRAM_PAGE_BYTES;
        const uint8_t target[] = {0xA0, 0x14, 0, (uint8_t)(offset >> 8)};
        r->stage = CST_PROGRAM_SELECT;
        int target_rc = io->xfer(io->ctx, target, sizeof(target), NULL, 0);
        if (target_rc != 0)
        {
            r->bus_rc = target_rc;
            return CST_PROGRAM_ERR_BUS;
        }
        io->delay_ms(io->ctx, 2);
        r->stage = CST_PROGRAM_TARGET_CHECK;
        rc = cst_program_echo(io, r, 0x14, target + 2, 2);
        if (rc != CST_PROGRAM_OK)
        {
            return rc;
        }

        r->stage = CST_PROGRAM_STAGE_DATA;
        uint8_t packet[2 + CST_PROGRAM_PAGE_BYTES];
        packet[0] = 0xA0;
        packet[1] = 0x18;
        for (unsigned i = 0; i < CST_PROGRAM_PAGE_BYTES; ++i)
        {
            packet[i + 2] = app[offset + i];
        }
        int packet_rc = io->xfer(io->ctx, packet, sizeof(packet), NULL, 0);
        if (packet_rc != 0)
        {
            r->bus_rc = packet_rc;
            return CST_PROGRAM_ERR_BUS;
        }
        io->delay_ms(io->ctx, 4);
        r->stage = CST_PROGRAM_DATA_CHECK;
        rc = cst_program_echo(io, r, 0x18, app + offset, CST_PROGRAM_PAGE_BYTES);
        if (rc != CST_PROGRAM_OK)
        {
            return rc;
        }
        r->stage = CST_PROGRAM_TARGET_RECHECK;
        rc = cst_program_echo(io, r, 0x14, target + 2, 2);
        if (rc != CST_PROGRAM_OK)
        {
            return rc;
        }
        /* Reject a stale success before issuing this page's command. */
        r->stage = CST_PROGRAM_READY;
        rc = cst_program_flag(io, r, 0x05, 0, 1);
        if (rc != CST_PROGRAM_OK)
        {
            return rc;
        }

        const uint8_t commit[] = {0xA0, 0x04, 0xEE};
        r->stage = CST_PROGRAM_COMMIT;
        r->commit_sent = true;
        int commit_rc = io->xfer(io->ctx, commit, sizeof(commit), NULL, 0);
        if (commit_rc != 0)
        {
            r->bus_rc = commit_rc;
            /* The command may have reached Boot. Never reissue it.
             * A conservative quiet interval is not proof of Flash idle. */
            io->delay_ms(io->ctx, 1000);
            return CST_PROGRAM_ERR_BUS;
        }
        io->delay_ms(io->ctx, 300);
        r->stage = CST_PROGRAM_WAIT_PAGE;
        rc = cst_program_flag(io, r, 0x05, 0x55, 50);
        if (rc != CST_PROGRAM_OK)
        {
            io->delay_ms(io->ctx, 1000);
            return rc;
        }
        r->stage = CST_PROGRAM_CLEAR_CHECK;
        rc = cst_program_flag(io, r, 0x05, 0, 1);
        if (rc != CST_PROGRAM_OK)
        {
            io->delay_ms(io->ctx, 1000);
            return rc;
        }
        r->pages_done = page + 1;
    }

    r->stage = CST_PROGRAM_SUM_READY;
    rc = cst_program_flag(io, r, 0x00, 0, 1);
    if (rc != CST_PROGRAM_OK)
    {
        return rc;
    }
    r->stage = CST_PROGRAM_SUM_REQUEST;
    const uint8_t sum_request[] = {0xA0, 0x03, 0x00};
    int request_rc = io->xfer(io->ctx, sum_request, sizeof(sum_request), NULL, 0);
    /* Let a possibly accepted checksum request finish before returning. */
    io->delay_ms(io->ctx, 500);
    if (request_rc != 0)
    {
        r->bus_rc = request_rc;
        return CST_PROGRAM_ERR_BUS;
    }
    r->stage = CST_PROGRAM_SUM_WAIT;
    rc = cst_program_flag(io, r, 0x00, 1, 50);
    if (rc != CST_PROGRAM_OK)
    {
        return rc;
    }
    r->stage = CST_PROGRAM_SUM_READ;
    const uint8_t sum_index[] = {0xA0, 0x08};
    uint8_t value[] = {(uint8_t)~expected, (uint8_t)~(expected >> 8)};
    int read_rc = io->xfer(io->ctx, sum_index, sizeof(sum_index), value, sizeof(value));
    if (read_rc != 0)
    {
        r->bus_rc = read_rc;
        return CST_PROGRAM_ERR_BUS;
    }
    r->checksum = (uint16_t)(value[0] | (value[1] << 8));
    if (r->checksum != expected)
    {
        return CST_PROGRAM_ERR_CHECKSUM;
    }
    r->stage = CST_PROGRAM_DONE;
    return CST_PROGRAM_OK;
}
