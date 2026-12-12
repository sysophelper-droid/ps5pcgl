PYTHON ?= python3
# Commands that reach the PS5 need macOS Local Network permission (system Python).
PYTHON_SYSTEM ?= /usr/bin/python3
CONTRACT_PYTHON = .toolchain/contract-python/bin/python

.PHONY: all setup doctor verify send diagnose capture test preview preview-ui2 fonts native install-screen update-screen capture-screen deploy-runtime service-setup service contract-setup service-check service-legacy clean
all:
	$(PYTHON) scripts/ps5.py build

setup:
	$(PYTHON) scripts/ps5.py setup

doctor:
	$(PYTHON) scripts/ps5.py doctor

verify:
	$(PYTHON) scripts/ps5.py verify

send:
	$(PYTHON) scripts/ps5.py send

diagnose:
	$(PYTHON) scripts/ps5.py diagnose

capture:
	$(PYTHON) scripts/ps5.py capture

contract-setup:
	$(PYTHON) scripts/contract_setup.py

test: contract-setup
	$(CONTRACT_PYTHON) scripts/contract_codegen.py --check
	$(CONTRACT_PYTHON) scripts/i18n.py codegen --check
	$(CONTRACT_PYTHON) scripts/i18n.py check
	$(CONTRACT_PYTHON) scripts/i18n.py extract --check
	$(CONTRACT_PYTHON) scripts/game_fixes_gen.py --check
	$(CONTRACT_PYTHON) -m unittest discover -s tests -v

preview:
	$(PYTHON) scripts/ps5.py preview

preview-ui2:
	$(PYTHON) scripts/ps5.py preview-ui2

fonts:
	$(PYTHON) scripts/ps5.py fonts

native:
	$(PYTHON) scripts/native_app.py build

install-screen:
	$(PYTHON) scripts/native_app.py install

update-screen:
	$(PYTHON) scripts/native_app.py update

capture-screen:
	$(PYTHON) scripts/native_app.py capture

# Runtime (PPSA99995) + prefix template over FTP: PS5_HOST, PS5_FTP_PORT (2121), DEPLOY_ARGS=--dry-run.
# TRANSPORT=auto|ftp|http (auto: FTP, refused -> web file manager over HTTP), PS5_HTTP_PORT (8888).
deploy-runtime:
	$(PYTHON_SYSTEM) scripts/runtime_deploy.py $(if $(TRANSPORT),--transport $(TRANSPORT)) $(DEPLOY_ARGS)

service-setup:
	$(PYTHON) scripts/service.py setup
	npm --prefix service ci --ignore-scripts --no-audit --no-fund

service: service-setup
	node service/src/main.ts serve --fixtures

service-legacy: contract-setup
	$(CONTRACT_PYTHON) scripts/service.py serve --fixtures

service-check:
	npm --prefix service ci --ignore-scripts --no-audit --no-fund
	npm --prefix service run check
	npm --prefix service test

clean:
	$(PYTHON) scripts/ps5.py clean
