# -----------------------------------------------------------------------------
# Кореневий Makefile — обгортка над Docker-тулчейном.
# Прошивку збирає firmware/firmware.mk всередині контейнера. Згенерований CubeMX
# firmware/Makefile не використовується: CubeMX перезаписує його при кожній генерації.
#
#   make build    — зібрати прошивку: firmware/build/firmware.{elf,bin,hex}
#                   ЛР4: вимірювальна збірка — make clean && make flash EXTRA_DEFS="-DSL_OS_COST=1"
#   make clean    — видалити артефакти збірки
#   make flash    — зібрати і прошити плату через ST-Link
#   make monitor  — відкрити UART-термінал (ST-Link VCP, 115200 8N1)
#   make test     — тести на ПК без плати: periph_check (ЛР1) + unit-тести драйверів
#   make coverage — unit-тести + покриття шару драйверів (gcov), поріг COV_MIN
#   make check-deps — правила залежностей між шарами (scripts/check_deps.sh)
#   make mem-report — ЛР3: звіти пам'яті firmware/build/mem/ (size, nm, .su)
#   make fw-check — єдина прошивка: FreeRTOS, QP/C (ЛР5), усі модулі, git-хеш у .elf
#   make ao-check — ЛР5: в App/ немає API синхронізації і затримок FreeRTOS / HAL
#   make lab3     — ЛР3 (I10): усе разом, як CI (docs/lab_3/lab3-build.md)
#   make host-checks — ЛР3 (I11): усі перевірки без плати + лог tests/build/I11_host_checks.log
#   make image    — (пере)зібрати Docker-образ з docker/Dockerfile
#
# Налаштування під конкретний комп'ютер (шлях до прошивальника, COM-порт)
# задаються у local.mk, який не комітиться. Шаблон — local.mk.example.
# -----------------------------------------------------------------------------

-include local.mk

IMAGE     ?= stm32-builder
FW_DIR    := firmware
FW_MAKE   := make -C $(FW_DIR) -f firmware.mk
BUILD_DIR := $(FW_DIR)/build
TARGET    := firmware
TESTS_DIR := tests
BAUD      ?= 115200
JOBS      ?= 4

# Git Bash (MSYS) інакше перетворює /workspace на C:/Program Files/Git/workspace
export MSYS_NO_PATHCONV := 1

ifeq ($(OS),Windows_NT)
  DOCKER_USER :=
  PROGRAMMER  ?= STM32_Programmer_CLI
  FLASH_CMD    = "$(PROGRAMMER)" -c port=SWD -w $(BUILD_DIR)/$(TARGET).hex -v -rst
  PORT        ?= COM3
  MONITOR_CMD  = python -m serial.tools.miniterm $(PORT) $(BAUD)
else
  # --user: щоб файли в build/ належали користувачу, а не root
  DOCKER_USER := --user $(shell id -u):$(shell id -g)
  FLASH_CMD    = st-flash --reset write $(BUILD_DIR)/$(TARGET).bin 0x08000000
  PORT        ?= $(firstword $(wildcard /dev/ttyACM* /dev/tty.usbmodem*))
  MONITOR_CMD  = picocom -b $(BAUD) --imap lfcrlf $(PORT)
endif

# ЛР3: git-хеш збірки обчислюється на хості і передається в Docker; «-dirty» —
# у робочій копії є незакомічені зміни відстежуваних файлів
GIT_REV   := $(shell git rev-parse --short HEAD 2>/dev/null)
GIT_DIRTY := $(if $(GIT_REV),$(shell git status --porcelain --untracked-files=no 2>/dev/null))
GIT_HASH  ?= $(if $(GIT_REV),$(GIT_REV)$(if $(GIT_DIRTY),-dirty),nogit)

DOCKER_RUN = docker run --rm $(DOCKER_USER) -v "$(CURDIR):/workspace" -w /workspace $(IMAGE)

.DEFAULT_GOAL := build
.PHONY: build clean test coverage check-deps flash monitor image help mem-report tools-test \
        fw-check ao-check lab3 version host-checks os-scenarios qp-scenarios
REQUIRE_GIT ?= 0

# Образ збирається з кешу за секунду, тому build завжди спирається на актуальний Dockerfile
image:
	docker build -q -t $(IMAGE) docker/

# ---- ЛР4 (H05): збірки сценаріїв ОС (docs/lab_4/os-scenarios.md §1) ----------------
# make build OS_SCENARIO=N [OS_VARIANT=A|B] — одна збірка в firmware/build/os/<лог>/;
# make flash OS_SCENARIO=N …               — прошити її;
# make os-scenarios                         — усі 10, копії .bin у firmware/build/os/<лог>.bin.
# Без OS_SCENARIO — звичайна прошивка ЛР4, жоден сценарій не ввімкнений.
OS_SCENARIO ?=
OS_VARIANT  ?= A
# №2: стек env = виміряний пік (STACK task=env used=472 Б, M02) − 64 Б = 408 Б = 102 слова
OS_ENV_STACK_WORDS ?= 102
# №5: heap ОС, менший за динамічний запит OS_DYN_BYTES з Core/Src/os_scenario.c
OS_HEAP_BYTES ?= 1024

OS_LIST := 1A 1B 2A 2B 3A 4A 4B 5A 6A 6B
OS_NAME_1A := OS-1-mutex
OS_NAME_1B := OS-1-sem
OS_NAME_2A := OS-2-check2
OS_NAME_2B := OS-2-check0
OS_NAME_3A := OS-3-starvation
OS_NAME_4A := OS-4-nowait
OS_NAME_4B := OS-4-timeout
OS_NAME_5A := OS-5-heap
OS_NAME_6A := OS-6-tick1000
OS_NAME_6B := OS-6-tick100
OS_DEFS_1A := -DOS_SCENARIO=1 -DTBD_SPI_MUTEX_MS=0xFFFFFFFFU
OS_DEFS_1B := $(OS_DEFS_1A) -DPLATFORM_SPI_BINARY_SEM
OS_DEFS_2A := -DOS_SCENARIO=2 -DTBD_STACK_ENV_WORDS=$(OS_ENV_STACK_WORDS)U -DconfigCHECK_FOR_STACK_OVERFLOW=2
OS_DEFS_2B := -DOS_SCENARIO=2 -DTBD_STACK_ENV_WORDS=$(OS_ENV_STACK_WORDS)U -DconfigCHECK_FOR_STACK_OVERFLOW=0
OS_DEFS_3A := -DOS_SCENARIO=3
OS_DEFS_4A := -DOS_SCENARIO=4 -DOS_VARIANT_B=0
OS_DEFS_4B := -DOS_SCENARIO=4 -DOS_VARIANT_B=1
OS_DEFS_5A := -DOS_SCENARIO=5 -DconfigTOTAL_HEAP_SIZE=$(OS_HEAP_BYTES)U
OS_DEFS_6A := -DOS_SCENARIO=6 -DconfigTICK_RATE_HZ=1000
OS_DEFS_6B := -DOS_SCENARIO=6 -DconfigTICK_RATE_HZ=100

# Без сценарію — лише EXTRA_DEFS з командного рядка (вимірювальні збірки M02)
FW_BUILD_ARGS := EXTRA_DEFS="$(EXTRA_DEFS)"
ifneq ($(OS_SCENARIO),)
  # Сценарії 3 і 5 без варіантів: OS_VARIANT ігнорується
  OS_KEY  := $(OS_SCENARIO)$(if $(filter 3 5,$(OS_SCENARIO)),A,$(OS_VARIANT))
  OS_NAME := $(OS_NAME_$(OS_KEY))
  ifeq ($(OS_NAME),)
    $(error OS_SCENARIO=$(OS_SCENARIO) OS_VARIANT=$(OS_VARIANT): такої збірки немає, є: $(OS_LIST))
  endif
  FW_BUILD_ARGS := BUILD_DIR=build/os/$(OS_NAME) 'EXTRA_DEFS=$(OS_DEFS_$(OS_KEY)) $(EXTRA_DEFS) -DOS_SCENARIO_NAME=\"$(OS_NAME)\"'
  BUILD_DIR     := $(FW_DIR)/build/os/$(OS_NAME)
endif

# ---- ЛР5 (H06): збірки сценаріїв QP/C (docs/lab_5/qp-scenarios.md §1) ---------------
# make build QP_SCENARIO=N [QP_VARIANT=A|B] — одна збірка в firmware/build/qp/<лог>/;
# make flash QP_SCENARIO=N …               — прошити її;
# make qp-scenarios                         — усі зі списку QP_LIST, копії .bin у firmware/build/qp/<лог>.bin.
# Без QP_SCENARIO — звичайна прошивка ЛР5.
QP_SCENARIO ?=
QP_VARIANT  ?= A
# №22: стек AO Env на 64 Б менший за виміряний пік. TBD_: поки немає STACK task=Env з S3 на ЛР5 —
# значення ЛР4 (задача env, 472 Б − 64 Б = 102 слова); перемірити й замінити
QP_ENV_STACK_WORDS ?= $(OS_ENV_STACK_WORDS)

# Сценарії без варіантів (ключ — лише номер)
QP_NO_VARIANT := 21 22 36
QP_LIST := 21 22 23A 23B 26A 26B 31A 31B 31C 32A 32B 33A 33B 34A 35A 35B 36
QP_NAME_21  := QP-21-inversion
QP_NAME_22  := QP-22-stack
QP_NAME_23A := QP-23-busy-short
QP_NAME_23B := QP-23-busy-long
QP_NAME_26A := QP-26-tick1000
QP_NAME_26B := QP-26-tick200
QP_NAME_31A := QP-31-mutex
QP_NAME_31B := QP-31-mutex-inv
QP_NAME_31C := QP-31-owner-inv
QP_NAME_32A := QP-32-storage-block
QP_NAME_32B := QP-32-bus-wait
QP_NAME_33A := QP-33-capture-one-step
QP_NAME_33B := QP-33-lock-30ms
QP_NAME_34A := QP-34-line-assert
QP_NAME_35A := QP-35-pool-task
QP_NAME_35B := QP-35-pool-isr
QP_NAME_36  := QP-36-late-done
QP_DEFS_21  := -DQF_MAX_ACTIVE=11U
QP_DEFS_23A := -DQP23_WINDOW_MS=100U
QP_DEFS_23B := -DQP23_WINDOW_MS=1000U
QP_DEFS_22  := -DTBD_STACK_ENV_WORDS=$(QP_ENV_STACK_WORDS)U -DconfigCHECK_FOR_STACK_OVERFLOW=2
QP_DEFS_26A := -DconfigTICK_RATE_HZ=1000
QP_DEFS_26B := -DconfigTICK_RATE_HZ=200
# 31: I²C під м'ютексом у задачі клієнта замість I2cBus (A), + hog (B), звичайна + hog (C)
QP_DEFS_31A := -DQP_SCN_I2C_MUTEX=1
QP_DEFS_31B := -DQP_SCN_I2C_MUTEX=1 -DQP_SCN_HOG=1
QP_DEFS_31C := -DQP_SCN_HOG=1
QP_DEFS_32A := -DQP_SCN_STORAGE_BLOCK=1
QP_DEFS_32B := -DQP_SCN_BUS_WAIT_MS=5U
# 33 A: кадр одним кроком без вікна зйомки; CAM_TIMEOUT 200 мс — CANCEL приходить посеред кадру
QP_DEFS_33A := -DQP_SCN_CAMERA_ONE_STEP=1 -DTBD_CAM_RESULT_TIMEOUT_MS=200U
# 33 B: Security кожні 100 мс шле Lock тестову QP_SAMPLE, Lock працює на ній 30 мс без блокування
QP_DEFS_33B := -DQP_SCN_LOCK_WORK_MS=30U
# 34 A: черга Console (8) менша за пул LINE (16) — першою переповнюється черга (qf_port), а не пул
QP_DEFS_34A := -DQP_SCN_LINE_ASSERT=1 -DTBD_CONSOLE_QUEUE_LEN=8U -DTBD_POOL_LINE_BLOCKS=16U
QP_DEFS_35A := -DQP_SCN_POOL_TINY=1 -DTBD_POOL_SMALL_BLOCKS=1U
# 36: тайм-аут кадру в Lock коротший за зйомку (≈ 1,9 с з записом), без CANCEL — запізнілий CAPTURE_DONE
QP_DEFS_36  := -DTBD_CAM_RESULT_TIMEOUT_MS=200U -DQP_SCN_CAM_NO_CANCEL=1
# 35 A: рядок FATAL з сигналом події, на якій вичерпався пул (qp_scenario.c, обгортка QF_newX_)
QP_LD_35A   := -Wl,--wrap=QF_newX_
# 35 B: пробудження кнопок з ISR — з пулу, кнопкам доступний 1 блок (bsp.c, scn_button_evt)
QP_DEFS_35B := -DQP_SCN_ISR_POOL_ONE=1

ifneq ($(QP_SCENARIO),)
  ifneq ($(OS_SCENARIO),)
    $(error QP_SCENARIO і OS_SCENARIO разом не задаються)
  endif
  QP_VAR  := $(if $(filter $(QP_NO_VARIANT),$(QP_SCENARIO)),,$(QP_VARIANT))
  QP_KEY  := $(QP_SCENARIO)$(QP_VAR)
  QP_NAME := $(QP_NAME_$(QP_KEY))
  ifeq ($(QP_NAME),)
    $(error QP_SCENARIO=$(QP_SCENARIO) QP_VARIANT=$(QP_VARIANT): такої збірки немає, є: $(QP_LIST))
  endif
  FW_BUILD_ARGS := BUILD_DIR=build/qp/$(QP_NAME) 'EXTRA_DEFS=-DQP_SCENARIO=$(QP_SCENARIO) $(QP_DEFS_$(QP_KEY)) $(EXTRA_DEFS) -DQP_SCENARIO_NAME=\"$(QP_NAME)\" -DQP_VARIANT_NAME=\"$(if $(QP_VAR),$(QP_VAR),-)\"' 'EXTRA_LDFLAGS=$(QP_LD_$(QP_KEY))'
  BUILD_DIR     := $(FW_DIR)/build/qp/$(QP_NAME)
endif

build: image
	$(DOCKER_RUN) $(FW_MAKE) -j$(JOBS) all GIT_HASH=$(GIT_HASH) $(FW_BUILD_ARGS)

# Усі 10 збірок сценаріїв ОС однією командою (критерій Done H05)
os-scenarios: image
	$(foreach k,$(OS_LIST),$(MAKE) --no-print-directory build OS_SCENARIO=$(firstword $(subst A, ,$(subst B, ,$(k)))) OS_VARIANT=$(lastword $(subst 1, ,$(subst 2, ,$(subst 3, ,$(subst 4, ,$(subst 5, ,$(subst 6, ,$(k)))))))) && cp $(FW_DIR)/build/os/$(OS_NAME_$(k))/$(TARGET).bin $(FW_DIR)/build/os/$(OS_NAME_$(k)).bin && ) true
	@echo "OS-SCENARIOS: PASS — 10 збірок, git=$(GIT_HASH):"
	@ls -1 $(FW_DIR)/build/os/*.bin

# Усі збірки сценаріїв QP/C однією командою (критерій Done H06). Ключ 26A → QP_SCENARIO=26 QP_VARIANT=A
qp-scenarios: image
	@set -e; for k in $(QP_LIST); do \
	  n=$$(echo $$k | tr -d 'ABC'); v=$$(echo $$k | tr -d '0-9'); \
	  $(MAKE) --no-print-directory build QP_SCENARIO=$$n QP_VARIANT=$${v:-A}; \
	done
	@$(foreach k,$(QP_LIST),cp $(FW_DIR)/build/qp/$(QP_NAME_$(k))/$(TARGET).bin $(FW_DIR)/build/qp/$(QP_NAME_$(k)).bin;)
	@echo "QP-SCENARIOS: PASS — $(words $(QP_LIST)) збірок, git=$(GIT_HASH):"
	@ls -1 $(FW_DIR)/build/qp/*.bin

mem-report: build
	$(DOCKER_RUN) $(FW_MAKE) mem-report GIT_HASH=$(GIT_HASH)

clean: image
	$(DOCKER_RUN) $(FW_MAKE) clean
	$(DOCKER_RUN) make -C $(TESTS_DIR) clean

# Тести збираються звичайним gcc у тому ж образі (build-essential)
test: image
	$(DOCKER_RUN) make -C $(TESTS_DIR) run

coverage: image
	$(DOCKER_RUN) make -C $(TESTS_DIR) coverage

# ЛР3 (I08): експорт кадру C → UART-лог → tools/frame_decode.py → PNG, без плати
tools-test: image
	$(DOCKER_RUN) make -C $(TESTS_DIR) tools

# Правила залежностей між шарами Core / Platform / Devices / App
# tr прибирає CR: на Windows скрипт може прийти з CRLF, а sh у контейнері його не розбере
check-deps: image
	$(DOCKER_RUN) sh -c "tr -d '\r' < scripts/check_deps.sh | sh"

# ЛР5: правила активних об'єктів (методичка §4.4) — без xSemaphore / xQueue / vTaskDelay /
# TaskNotify / EventGroup / xTimer і HAL_Delay в App/. Винятки — scripts/ao_rules_exceptions.txt
ao-check: image
	$(DOCKER_RUN) python3 scripts/check_ao_rules.py

# ЛР4 (H06): зібрана прошивка — одна, з FreeRTOS, з усіма модулями і цим git-хешем.
# REQUIRE_GIT=1 (CI) — збірка без git (nogit) є помилкою.
# RTOS_REQUIRED=1 — прошивка без FreeRTOS є помилкою (з K02 — за замовчуванням).
# RTOS_REQUIRED=0 — лише попередження: для збірок без ядра.
# QP_REQUIRED — те саме для QP/C: з K02 (ЛР5) за замовчуванням 1, тут і в ci.yml.
RTOS_REQUIRED ?= 1
QP_REQUIRED ?= 1
fw-check: build
	$(DOCKER_RUN) sh -c "tr -d '\r' < scripts/check_firmware.sh | GIT_HASH=$(GIT_HASH) REQUIRE_GIT=$(REQUIRE_GIT) RTOS_REQUIRED=$(RTOS_REQUIRED) QP_REQUIRED=$(QP_REQUIRED) sh"

# Який хеш отримає прошивка, якщо зібрати зараз
version:
	@echo GIT_HASH=$(GIT_HASH)

# ЛР3 (I10): повна перевірка єдиної прошивки — ті самі кроки, що в CI
lab3: check-deps ao-check fw-check mem-report host-checks
	@echo "LAB3: PASS git=$(GIT_HASH) — check-deps, ao-check, build, fw-check, mem-report, host-checks (test, coverage, tools, python)"

# ЛР3 (I11): усі перевірки без плати одним запуском — check-deps, periph_check, усі
# Unity-набори з покриттям, self_test, tools (кадр → PNG), Python-тести scripts/ і tools/.
# Повний вивід і підсумок — tests/build/I11_host_checks.log (docs/lab_3/host-tests.md)
host-checks: image
	$(DOCKER_RUN) python3 scripts/host_checks.py --git $(GIT_HASH) --out tests/build/I11_host_checks.log

flash: build
	$(FLASH_CMD)

monitor:
	$(MONITOR_CMD)

help:
	@echo make build   - build firmware in Docker
	@echo make clean   - remove build artifacts
	@echo make test    - run host tests with mocked HAL, no board needed
	@echo make coverage - host unit tests + driver coverage, COV_MIN=90
	@echo make tools-test - frame export: C -> UART log -> tools/frame_decode.py -> PNG
	@echo make check-deps - check include rules between firmware layers
	@echo make ao-check - LR5 no FreeRTOS sync/delay API and HAL_Delay in firmware/App
	@echo make mem-report - LR3 memory reports in firmware/build/mem
	@echo make fw-check - single firmware: FreeRTOS, QP/C (QP_REQUIRED=1 strict), all modules strong, git hash in .elf
	@echo make lab3    - LR3 full check: check-deps ao-check build fw-check mem-report host-checks
	@echo make host-checks - LR3 all checks without board + tests/build/I11_host_checks.log
	@echo make version - print GIT_HASH that the next build will embed
	@echo make flash   - build and flash the board via ST-Link
	@echo "make build OS_SCENARIO=N [OS_VARIANT=A|B] - LR4 OS scenario build (make flash OS_SCENARIO=... to flash it)"
	@echo make os-scenarios - all 10 OS scenario builds into firmware/build/os/NAME.bin
	@echo "make build QP_SCENARIO=N [QP_VARIANT=A|B] - LR5 QP/C scenario build (make flash QP_SCENARIO=... to flash it)"
	@echo make qp-scenarios - all QP/C scenario builds into firmware/build/qp/NAME.bin
	@echo make monitor - open UART terminal, PORT=$(PORT) BAUD=$(BAUD)
	@echo make image   - rebuild Docker image
	