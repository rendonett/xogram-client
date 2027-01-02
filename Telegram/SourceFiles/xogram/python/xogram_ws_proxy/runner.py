# This file is part of xogram, a fork of AyuGram Desktop.
# Bridge between xogram C++ WsBridge and Flowseal/tg-ws-proxy engine (MIT).
from __future__ import annotations

import asyncio
import errno
import logging
import os
import re
import threading
import time
from collections import deque
from typing import Any, Dict, Optional

from .proxy import tg_ws_proxy
from .proxy.balancer import balancer
from .proxy.config import (
    coerce_domain_list,
    parse_dc_ip_list,
    proxy_config,
    stop_cfproxy_domain_refresh,
)
from .proxy.stats import stats
from .proxy.utils import DomainCensorFilter

_lock = threading.Lock()
_thread: Optional[threading.Thread] = None
_loop: Optional[asyncio.AbstractEventLoop] = None
_stop_event: Optional[asyncio.Event] = None
_running = False
_port = 0
_ping_ms = -1
_last_error = ""
_logs: deque[str] = deque(maxlen=250)
_log_lock = threading.Lock()


class _RingHandler(logging.Handler):
    def emit(self, record: logging.LogRecord) -> None:
        global _last_error
        try:
            msg = self.format(record)
        except Exception:
            return
        with _log_lock:
            _logs.append(msg)
        if record.levelno >= logging.WARNING:
            short = record.getMessage()
            if len(short) > 180:
                short = short[:177] + "..."
            with _lock:
                _last_error = short


def _configure_logging(verbose: bool) -> None:
    logger = logging.getLogger("tg-mtproto-proxy")
    logger.setLevel(logging.DEBUG if verbose else logging.INFO)
    logger.propagate = False
    if not any(isinstance(h, _RingHandler) for h in logger.handlers):
        handler = _RingHandler()
        handler.setFormatter(logging.Formatter(
            "%(asctime)s [%(levelname)s] %(message)s",
            datefmt="%H:%M:%S",
        ))
        handler.addFilter(DomainCensorFilter())
        logger.addHandler(handler)
    logging.getLogger("httpx").setLevel(logging.WARNING)
    logging.getLogger("httpcore").setLevel(logging.WARNING)
    logging.getLogger("hpack").setLevel(logging.WARNING)


def _diagnose_error(exc: BaseException) -> str:
    if isinstance(exc, OSError):
        err = exc.errno
        winerr = getattr(exc, "winerror", None)
        if err == errno.EADDRINUSE or winerr == 10048:
            return "Port is already in use"
        if err == errno.EACCES or winerr == 10013:
            return "Permission denied to bind local port"
        if err in (errno.EADDRNOTAVAIL, errno.EFAULT) or winerr in (10049, 10014):
            return "Cannot bind 127.0.0.1 (check firewall/loopback)"
    text = str(exc).strip()
    return text if text else exc.__class__.__name__


def _notify_cpp() -> None:
    try:
        import _xogram
        if hasattr(_xogram, "ws_proxy_notify"):
            _xogram.ws_proxy_notify()
    except Exception:
        pass


def _parse_dc_ips(raw: Any) -> Dict[int, str]:
    if isinstance(raw, dict):
        out: Dict[int, str] = {}
        for k, v in raw.items():
            try:
                dc = int(k)
            except (TypeError, ValueError):
                continue
            val = str(v).strip()
            if dc > 0 and val:
                out[dc] = val
        return out
    if isinstance(raw, str):
        items = [p.strip() for p in re.split(r"[,;\s]+", raw) if p.strip()]
    elif isinstance(raw, (list, tuple)):
        items = [str(p).strip() for p in raw if str(p).strip()]
    else:
        return {}
    out = {}
    for entry in items:
        try:
            out.update(parse_dc_ip_list([entry]))
        except ValueError:
            pass
    return out


def _active_route() -> str:
    pairs = [
        (int(stats.connections_h2), "CF+H2"),
        (int(stats.connections_cfproxy), "CF"),
        (int(stats.connections_fronting), "Front"),
        (int(stats.connections_ws), "WS"),
        (int(stats.connections_tcp_fallback), "Direct"),
    ]
    best_cnt, best_name = max(pairs, key=lambda x: x[0])
    if best_cnt > 0:
        return best_name
    if proxy_config.fallback_cfproxy and proxy_config.cfproxy_h2_media:
        return "WS/CF"
    return "WS"


def _snapshot_tuple() -> tuple:
    return (
        _running,
        _port,
        _ping_ms,
        _active_route(),
        stats.connections_active,
        stats.connections_total,
        stats.connections_ws,
        stats.connections_h2,
        stats.connections_cfproxy,
        stats.connections_fronting,
        stats.connections_tcp_fallback,
        stats.ws_errors + stats.connections_bad + stats.h2_errors,
        stats.pool_hits,
        stats.pool_misses,
        stats.bytes_up,
        stats.bytes_down,
        _last_error,
    )


def get_stats() -> Dict[str, Any]:
    with _lock:
        running = _running
        port = _port
        ping_ms = _ping_ms
        last_error = _last_error
    return {
        "running": running,
        "port": port,
        "ping_ms": int(ping_ms),
        "route": _active_route() if running else "",
        "active": int(stats.connections_active),
        "total": int(stats.connections_total),
        "via_ws": int(stats.connections_ws),
        "via_h2": int(stats.connections_h2),
        "via_cf": int(stats.connections_cfproxy),
        "via_fronting": int(stats.connections_fronting),
        "via_fallback": int(stats.connections_tcp_fallback),
        "failed": int(stats.ws_errors + stats.connections_bad + stats.h2_errors),
        "pool_hits": int(stats.pool_hits),
        "pool_misses": int(stats.pool_misses),
        "sent": int(stats.bytes_up),
        "received": int(stats.bytes_down),
        "last_error": last_error,
        "cf_domains": len(balancer.domains),
    }


def get_logs() -> str:
    with _log_lock:
        return "\n".join(_logs)


def stop() -> Dict[str, Any]:
    global _thread, _loop, _stop_event, _running, _port
    with _lock:
        thread = _thread
        loop = _loop
        stop_ev = _stop_event
        _thread = None
        _loop = None
        _stop_event = None
    stop_cfproxy_domain_refresh()
    if loop is not None and stop_ev is not None:
        try:
            loop.call_soon_threadsafe(stop_ev.set)
        except RuntimeError:
            pass
    if thread is not None and thread.is_alive() and thread is not threading.current_thread():
        thread.join(timeout=4.0)
    with _lock:
        _running = False
        _port = 0
        _ping_ms = -1
    _notify_cpp()
    return get_stats()


def start(config: Dict[str, Any]) -> Dict[str, Any]:
    global _thread, _loop, _stop_event, _running, _port, _last_error

    stop()

    verbose = bool(config.get("verbose", False))
    _configure_logging(verbose)
    with _log_lock:
        _logs.clear()

    proxy_config.host = str(config.get("host") or "127.0.0.1").strip() or "127.0.0.1"
    proxy_config.port = max(0, int(config.get("port", 0) or 0))
    secret = str(config.get("secret") or "").strip().lower()
    if len(secret) != 32:
        secret = os.urandom(16).hex()
    proxy_config.secret = secret
    proxy_config.dc_redirects = _parse_dc_ips(config.get("dc_ips", ""))
    proxy_config.fallback_cfproxy = bool(config.get("cf_proxy", True))
    proxy_config.cfproxy_auto_refresh = bool(config.get("cf_auto_refresh", True))
    proxy_config.cfproxy_h2_media = bool(config.get("cf_h2", True))
    proxy_config.cfproxy_user_domains = coerce_domain_list(
        config.get("cf_user_domains", "")
    )
    proxy_config.cfproxy_worker_domains = coerce_domain_list(
        config.get("cf_worker_domains", "")
    )
    proxy_config.fake_tls_domain = str(config.get("fake_tls_domain") or "").strip()
    proxy_config.disable_secure = bool(config.get("no_secure", False))
    proxy_config.pool_size = max(0, min(32, int(config.get("pool_size", 4))))
    proxy_config.buffer_size = max(16, min(4096, int(config.get("buf_kb", 256)))) * 1024
    proxy_config.force_test_dc = bool(config.get("force_test_dc", False))
    proxy_config.proxy_protocol = False

    stats.reset()
    with _lock:
        _running = False
        _port = 0
        _ping_ms = -1
        _last_error = ""

    ready = threading.Event()

    async def _entry() -> None:
        global _loop, _stop_event, _running, _port, _last_error
        loop = asyncio.get_running_loop()
        stop_ev = asyncio.Event()
        with _lock:
            _loop = loop
            _stop_event = stop_ev

        def _on_ready(bound_port: int) -> None:
            global _running, _port
            with _lock:
                _running = True
                _port = int(bound_port)
            ready.set()
            _notify_cpp()

        async def _stats_pusher() -> None:
            prev = None
            try:
                while not stop_ev.is_set():
                    await asyncio.sleep(0.4)
                    snap = _snapshot_tuple()
                    if snap != prev:
                        prev = snap
                        _notify_cpp()
            except asyncio.CancelledError:
                pass

        async def _ping_probe() -> None:
            global _ping_ms
            try:
                await asyncio.sleep(1.2)
                while not stop_ev.is_set():
                    targets = []
                    for _dc, ip in (proxy_config.dc_redirects or {}).items():
                        if ip:
                            targets.append((str(ip), 443))
                    if balancer.domains:
                        targets.append((str(balancer.domains[0]), 443))
                    targets.extend([("149.154.167.220", 443), ("1.1.1.1", 443)])
                    measured = -1
                    for host, port_num in targets[:4]:
                        if stop_ev.is_set():
                            break
                        t0 = time.monotonic()
                        try:
                            reader, writer = await asyncio.wait_for(
                                asyncio.open_connection(host, port_num),
                                timeout=2.8,
                            )
                            rtt = max(1, int(round((time.monotonic() - t0) * 1000.0)))
                            writer.close()
                            try:
                                await asyncio.wait_for(writer.wait_closed(), timeout=0.5)
                            except Exception:
                                pass
                            measured = rtt
                            break
                        except Exception:
                            continue
                    if measured > 0:
                        with _lock:
                            _ping_ms = measured if _ping_ms <= 0 else int(round(_ping_ms * 0.4 + measured * 0.6))
                        _notify_cpp()
                    for _ in range(16):
                        if stop_ev.is_set():
                            break
                        await asyncio.sleep(0.5)
            except asyncio.CancelledError:
                pass

        pusher = asyncio.create_task(_stats_pusher())
        pinger = asyncio.create_task(_ping_probe())
        try:
            await tg_ws_proxy._run(stop_ev, on_ready=_on_ready)
        except Exception as exc:
            err = _diagnose_error(exc)
            logging.getLogger("tg-mtproto-proxy").error("Proxy stopped: %s", err)
            with _lock:
                _last_error = err
        finally:
            pusher.cancel()
            pinger.cancel()
            for task in (pusher, pinger):
                try:
                    await task
                except asyncio.CancelledError:
                    pass
            with _lock:
                _running = False
                _port = 0
                _ping_ms = -1
                if _loop is loop:
                    _loop = None
                    _stop_event = None
            ready.set()
            _notify_cpp()

    def _worker() -> None:
        try:
            asyncio.run(_entry())
        except Exception as exc:
            with _lock:
                _running = False
                _port = 0
                _last_error = _diagnose_error(exc)
            ready.set()
            _notify_cpp()

    t = threading.Thread(target=_worker, name="xogram-ws-proxy", daemon=True)
    with _lock:
        _thread = t
    t.start()
    ready.wait(timeout=5.0)
    return get_stats()
