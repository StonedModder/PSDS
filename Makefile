UV ?= uv
PYTHON := $(UV) run --frozen --group dev python

.PHONY: setup test test-debug lint debug status

setup:
	$(UV) sync --frozen

test:
	$(PYTHON) -m pytest -q

test-debug:
	PYTHONPATH= $(PYTHON) -m pytest -q tests/debug

lint:
	$(UV) run --frozen --group dev ruff check debugger tests/debug

debug:
	$(PYTHON) -m debugger

status:
	$(PYTHON) -m debugger --help >/dev/null && echo "debugger entry point ok"
