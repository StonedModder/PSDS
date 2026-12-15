"""Threat limits for the PSDS web UI."""

# Request head (request line + headers) larger than this → 431.
MAX_REQUEST_HEAD = 8 * 1024

# Single upload body; matches builder.preflight._LIMIT.
MAX_UPLOAD_BYTES = 8 << 30

# Concurrent upload / job-log streams; excess → 503.
MAX_TRANSFERS = 2

# Outstanding upload tickets at once.
MAX_OPEN_TICKETS = 4

# Retained recomp jobs (finished ones are pruned past this).
MAX_JOBS = 8

# Paired pads remembered for the local session.
MAX_PADS = 4

# Log ring / tail window served by GET /api/logs.
MAX_LOG_LINES = 2000
MAX_LOG_TAIL_BYTES = 1 << 20

# Wrong Bearer tokens from one peer before a short lockout.
MAX_AUTH_FAILURES = 5
AUTH_LOCKOUT_SECONDS = 1.0

# Upload ticket lifetime.
TICKET_TTL_SECONDS = 600

# Live job log SSE idle keepalive interval (seconds).
JOB_LOG_KEEPALIVE_SECONDS = 15

TOKEN_BYTES = 32
TOKEN_HEX_LEN = TOKEN_BYTES * 2

DEFAULT_HOST = '127.0.0.1'
DEFAULT_PORT = 8765
