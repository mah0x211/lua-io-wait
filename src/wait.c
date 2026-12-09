/**
 *  Copyright (C) 2022 Masatoshi Fukunaga
 *
 *  Permission is hereby granted, free of charge, to any person obtaining a copy
 *  of this software and associated documentation files (the "Software"), to
 *  deal in the Software without restriction, including without limitation the
 *  rights to use, copy, modify, merge, publish, distribute, sublicense,
 *  and/or sell copies of the Software, and to permit persons to whom the
 *  Software is furnished to do so, subject to the following conditions:
 *
 *  The above copyright notice and this permission notice shall be included in
 *  all copies or substantial portions of the Software.
 *
 *  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
 *  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 *  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *  DEALINGS IN THE SOFTWARE.
 *
 */

#define _GNU_SOURCE
// depend
#include "lauxhlib.h"
#include "lua_errno.h"
// lua
#include <lauxlib.h>
// system
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <sys/select.h>

#if !defined(POLLRDHUP)
# define POLLRDHUP 0
#endif

static inline void push_ebadf(lua_State *L, int argidx, int fd)
{
    char msg[512];
    snprintf(msg, sizeof(msg), "invalid fd#%d:%d", argidx, fd);
    errno = EBADF;
    lua_errno_new_with_message(L, errno, "poll", msg);
}

// Convert the timeout seconds to the int milliseconds of poll().  The value
// is compared in floating point first, since converting a value outside the
// int range is undefined behavior: a longer timeout, math.huge included, is
// capped at INT_MAX milliseconds (about 24.8 days).  A negative value waits
// forever, and NaN is not a duration, so it times out at once like 0.
static inline int sec2msec(lua_Number sec)
{
    double msec = (double)sec * 1000;

    if (sec < 0) {
        return -1;
    } else if (sec != sec) {
        return 0;
    } else if (msec > INT_MAX) {
        return INT_MAX;
    }
    return (int)msec;
}

static inline int poll_lua(lua_State *L, struct pollfd *fds, nfds_t nfds,
                           int msec)
{
    int rc = poll(fds, nfds, msec);

    switch (rc) {
    case 0:
        // timeout
        lua_pushnil(L);
        lua_pushnil(L);
        lua_pushboolean(L, 1);
        return 3;

    case -1:
        // got error
        lua_pushnil(L);
        lua_errno_new(L, errno, "poll");
        if (errno != EINTR) {
            return 2;
        }
        // treat EINTR as timeout
        lua_pushboolean(L, 1);
        return 3;

    default:
        // selected
        for (nfds_t i = 0; i < nfds; i++) {
            if (fds[i].revents) {
                // report only first fd
                if (fds[i].revents & POLLNVAL) {
                    lua_pushnil(L);
                    push_ebadf(L, i + 1, fds[i].fd);
                    return 2;
                }

                lua_pushinteger(L, fds[i].fd);
                if (fds[i].revents & (POLLHUP | POLLRDHUP)) {
                    lua_pushnil(L);
                    lua_pushnil(L);
                    lua_pushboolean(L, 1);
                    return 4;
                }
                return 1;
            }
        }
        return luaL_error(L, "BUG: poll() returns unexpected value");
    }
}

static inline int waitevent_lua(lua_State *L, short events)
{
    int narg                      = lua_gettop(L);
    lua_Number sec                = luaL_optnumber(L, 2, -1);
    int msec                      = sec2msec(sec);
    int nfds                      = 0;
    struct pollfd fds[FD_SETSIZE] = {};

    // check first fd
    if (!lua_isnoneornil(L, 1)) {
        int fd = lauxh_checkinteger(L, 1);
        if (fd < 0) {
            lua_pushnil(L);
            push_ebadf(L, 1, fd);
            return 2;
        }
        fds[nfds].events = events;
        fds[nfds].fd     = fd;
        nfds++;
    }

    // check additional fds
    for (int i = 3; i <= narg; i++) {
        if (nfds >= FD_SETSIZE) {
            // too many fds
            errno = EINVAL;
            lua_pushnil(L);
            lua_errno_new(L, errno, "poll");
            return 2;
        } else if (lua_isnoneornil(L, i)) {
            // ignore nil
            continue;
        }

        fds[nfds].fd     = lauxh_checkinteger(L, i);
        fds[nfds].events = events;
        if (fds[nfds].fd < 0) {
            lua_pushnil(L);
            push_ebadf(L, nfds + 1, fds[nfds].fd);
            return 2;
        }
        nfds++;
    }

    if (!nfds) {
        // do nothing if no file descriptors are specified
        return 0;
    }

    // wait until usable or exceeded timeout
    lua_settop(L, 0);
    return poll_lua(L, fds, nfds, msec);
}

static int writable_lua(lua_State *L)
{
    return waitevent_lua(L, POLLOUT | POLLNVAL | POLLHUP | POLLERR);
}

static int readable_lua(lua_State *L)
{
    return waitevent_lua(L, POLLIN | POLLPRI | POLLRDHUP);
}

static int fdsetsize_lua(lua_State *L)
{
    lua_pushinteger(L, FD_SETSIZE);
    return 1;
}

LUALIB_API int luaopen_io_wait(lua_State *L)
{
    lua_errno_loadlib(L);

    lua_createtable(L, 0, 2);
    lauxh_pushfn2tbl(L, "fdsetsize", fdsetsize_lua);
    lauxh_pushfn2tbl(L, "readable", readable_lua);
    lauxh_pushfn2tbl(L, "writable", writable_lua);

    return 1;
}
