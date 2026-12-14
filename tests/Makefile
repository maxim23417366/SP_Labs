# -----------------------------------------------------------------------------
# Хостові тести: звичайний gcc, без ARM-тулчейну і без плати.
# З кореня репозиторію запускаються в Docker: make test / make coverage
#
#   make run       — periph_check (ЛР1) + unit-тести драйверів і App/ (Unity)
#                    + тест форматування self-test (selftest)
#                    + ЛР3 (I07): OV7670 і алгоритм захоплення DVP (Platform/camera_dvp.c)
#                    + ЛР3: прийом USART2 через DMA-кільце (Platform/uart_rx.c, test_uart_rx)
#                    + ЛР4 (K06): кільце фронтів кнопок коду (Platform/key_edges.c, test_key_edges)
#                    + ЛР4: вивід USART2 через кільце і TXE (Platform/uart_tx.c, test_uart_tx)
#   make coverage  — unit-тести + покриття firmware/Devices/*.c (поріг COV_MIN)
#                    і firmware/App/*.c (поріг COV_MIN_APP), gcov
#   make run-<name> — зібрати і запустити один тест, напр. make run-sl_fsm
#                    (unit/test_<name>.c); run-hooks_weak — слабкі хуки без sl_*
#   make clean
# -----------------------------------------------------------------------------

FW_DEV  := ../firmware/Devices
FW_APP  := ../firmware/App
FW_PLAT := ../firmware/Platform
UNITY   := vendor/unity
BUILD   := build
COV_MIN ?= 90

CC := gcc
# Свій код (драйвери, test doubles, тести): усі попередження — помилки
CFLAGS_OWN    := -std=gnu11 -Wall -Wextra -Werror -O0 -g -I$(FW_DEV) -Idoubles -Ivectors -I$(UNITY)
# Вендорський Unity: попередження вимкнені цілеспрямовано і лише для нього
CFLAGS_VENDOR := -std=gnu11 -O0 -g -w
COVFLAGS      := --coverage
# App/ і fake_platform додатково бачать App/*.h і platform.h (лише його з Platform/:
# решта Platform/ залежить від HAL і на ПК не збирається)
# ЛР5 (K02): App/ підключає qpc.h (активні об'єкти). На ПК — QP/C 8.1.6 з тим самим
# App/qp_config.h, але з хостовим портом qp_host/ (один потік, цикл подій і тік крутить тест)
# замість ports/freertos прошивки
QPC     := ../firmware/Middlewares/qpc
QP_HOST := qp_host
CFLAGS_APP     = $(CFLAGS_OWN) -I$(FW_APP) -I$(FW_APP)/ao -I$(FW_PLAT) -I$(QP_HOST) -I$(QPC)/include

DRIVERS := bmp180 dht11 lsm303d mpu6050 w25q64 crc32 flash_log frame_store ov7670
DOUBLES := fake_i2c mock_spi fake_delay fake_w25q64

# Модулі Devices/, що працюють поверх інших: тест лінкується і з ними
DRV_DEPS_flash_log   := w25q64 crc32
DRV_DEPS_frame_store := w25q64 crc32

DRV_OBJS  := $(DRIVERS:%=$(BUILD)/dev/%.o)
DBL_OBJS  := $(DOUBLES:%=$(BUILD)/doubles/%.o)
UNITY_OBJ := $(BUILD)/vendor/unity.o
DRV_BINS  := $(DRIVERS:%=$(BUILD)/test_%)

# Тести App/ (перевірки стенда і команди без обладнання): кожен лінкується з усім App/,
# усіма драйверами і fake_platform (імітація platform.h)
# ЛР3 (K02–K09): модулі sl_* і їхні тести; кожен власник картки редагує лише свої файли
# ЛР3 (I04): evt — подієві мітки EVT; (I07): cam_test — CAM TEST, fake_camera;
# (I08): frame_export — експорт кадру на ПК; (I09): test_camera — з camera.c (див. нижче)
# (I10): sl_diag — рядки DIAG у STATS; test_firmware — набір App/*.c прошивки (див. нижче)
APP_SRCS  := app bench self_test stand_test perf sched app_tasks smartlock_hooks_weak app_os_weak event_queue stats cmd evt cam_test frame_export \
             sl_journal sl_camera_link sl_fsm sl_buttons sl_security sl_env storage storage_ops frames \
             sl_camera_frames sl_diag app_wait capture_gate
APP_TESTS := stand_test app sched rtos_passes fakes_lr3 sl_journal sl_fsm sl_buttons sl_security sl_env storage frames cam_test \
             sl_camera_frames sl_integration frame_export camera firmware app_os os_seam capture_gate qp_probe
APP_DBLS  := fake_platform fake_sensors fake_camera
APP_OBJS  := $(APP_SRCS:%=$(BUILD)/app/%.o) $(APP_DBLS:%=$(BUILD)/doubles/%.o)

# ЛР5 (K02): ядро QF / QEP на ПК — як у firmware.mk, плюс qf_actq.c (рідні черги AO замість
# черг FreeRTOS) і хостовий порт qp_host/qf_port.c. Вендорний код — без -Werror і без покриття
QP_SRCS     := qep_hsm qep_msm qf_act qf_actq qf_defer qf_dyn qf_mem qf_ps qf_qact qf_qeq qf_qmact qf_time
QP_OBJS     := $(QP_SRCS:%=$(BUILD)/qpc/%.o) $(BUILD)/qpc/qf_port.o
APP_BINS  := $(APP_TESTS:%=$(BUILD)/test_%)
APP_HDRS  := $(wildcard $(FW_APP)/*.h) $(FW_PLAT)/platform.h
COV_MIN_APP ?= 90

# Слабкі точки підключення (smartlock_hooks_weak.c): окремий бінарник БЕЗ модулів
# sl_* — інакше лінкер бере сильні реалізації і слабкі ніде не виконуються
HOOKS_WEAK_SRCS := $(filter-out sl_% app_wait,$(APP_SRCS))
HOOKS_WEAK_OBJS := $(HOOKS_WEAK_SRCS:%=$(BUILD)/app/%.o) $(APP_DBLS:%=$(BUILD)/doubles/%.o)
HOOKS_WEAK_BIN  := $(BUILD)/test_hooks_weak

# ЛР3 (I07): алгоритм захоплення кадру з Platform/ на моделі сигналів DVP (fake_dvp)
DVP_BIN   := $(BUILD)/test_camera_dvp
DVP_OBJS  := $(BUILD)/plat/camera_dvp.o $(BUILD)/doubles/fake_dvp.o $(BUILD)/doubles/fake_platform.o

# ЛР3: прийом USART2 через DMA-кільце з Platform/ на моделі DMA1 Stream5 (fake_uart_dma)
UART_BIN  := $(BUILD)/test_uart_rx
UART_OBJS := $(BUILD)/plat/uart_rx.o $(BUILD)/doubles/fake_uart_dma.o

# ЛР4 (K06, issue #54): кільце фронтів кнопок коду з Platform/ (без HAL, збирається як є)
KEYE_BIN  := $(BUILD)/test_key_edges
KEYE_OBJS := $(BUILD)/plat/key_edges.o

# ЛР4: вивід USART2 через кільце і переривання TXE на моделі регістрів (fake_uart_tx)
UTX_BIN   := $(BUILD)/test_uart_tx
UTX_OBJS  := $(BUILD)/plat/uart_tx.o $(BUILD)/doubles/fake_uart_tx.o

# ЛР5: AO-власники й Env (firmware/App/ao) на тому самому порту qp_host; doubles/ao_host — пули,
# черги, клієнт і Console для тестів. Новий тест — файл unit/ao/test_ao_<ім'я>.c.
FW_AO      := $(FW_APP)/ao
AO_SRCS    := $(notdir $(basename $(wildcard $(FW_AO)/*.c)))
AO_TESTS   := $(notdir $(basename $(wildcard unit/ao/test_ao_*.c)))
AO_BINS    := $(AO_TESTS:%=$(BUILD)/%)
AO_OBJS    := $(AO_SRCS:%=$(BUILD)/ao/%.o)
AOH_OBJS   := $(patsubst doubles/%.c,$(BUILD)/%.o,$(filter-out %/fake_console.c,$(wildcard doubles/ao_host/*.c)))
AO_HDRS    := $(wildcard $(FW_AO)/*.h) $(wildcard doubles/ao_host/*.h)
CFLAGS_AO   = $(CFLAGS_APP) -Idoubles/ao_host
# Решта коду — бібліотекою: лінкер бере лише потрібне, тож у тесті може бути свій AO_Console
AO_LIB     := $(BUILD)/libao.a

BINS      := $(DRV_BINS) $(APP_BINS) $(HOOKS_WEAK_BIN) $(DVP_BIN) $(UART_BIN) $(KEYE_BIN) $(UTX_BIN) $(AO_BINS)

DEV_HDRS  := $(wildcard $(FW_DEV)/*.h)
DBL_HDRS  := $(wildcard doubles/*.h)

.PHONY: all run periph unit selftest coverage tools clean
.SECONDARY: $(DRV_OBJS) $(DBL_OBJS) $(APP_OBJS) $(QP_OBJS) $(UNITY_OBJ) $(DVP_OBJS) $(UART_OBJS) $(KEYE_OBJS) $(UTX_OBJS) $(AO_OBJS) $(AOH_OBJS)

all: run

run: periph unit selftest

selftest:
	@mkdir -p $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror \
		-I../firmware/App -I../firmware/Devices \
		test_self_test.c ../firmware/App/self_test.c \
		-o $(BUILD)/test_self_test
	./$(BUILD)/test_self_test

periph:
	$(MAKE) -C periph_check run

# ЛР3 (I08): C → лог → Python → PNG. test_frame_export експортує тестовий кадр через
# задачу uart Super Loop у build/frame_export_host.log; frame_decode.py відновлює його,
# перевіряє CRC і звіряє побайтно з малюнком CAM PATTERN. Потрібен python3.
PYTHON ?= python3
tools: $(BUILD)/test_frame_export
	./$(BUILD)/test_frame_export
	$(PYTHON) ../tools/test_frame_decode.py
	$(PYTHON) ../tools/frame_decode.py $(BUILD)/frame_export_host.log \
		--out $(BUILD)/frame_export_host.png --expect-test-pattern

unit: $(BINS)
	@set -e; for t in $(BINS); do echo; echo "======== $$t"; ./$$t; done

run-%: $(BUILD)/test_%
	./$<

$(BUILD)/dev/%.o: $(FW_DEV)/%.c $(DEV_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_OWN) $(COVFLAGS) -c $< -o $@

$(BUILD)/doubles/%.o: doubles/%.c $(DBL_HDRS) $(DEV_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_OWN) -c $< -o $@

$(BUILD)/qpc/%.o: $(QPC)/src/qf/%.c $(FW_APP)/qp_config.h $(QP_HOST)/qp_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_VENDOR) -I$(FW_APP) -I$(QP_HOST) -I$(QPC)/include -c $< -o $@

$(BUILD)/qpc/qf_port.o: $(QP_HOST)/qf_port.c $(QP_HOST)/qp_port.h $(QP_HOST)/qp_host.h $(FW_APP)/qp_config.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_OWN) -I$(FW_APP) -I$(QP_HOST) -I$(QPC)/include -c $< -o $@

$(BUILD)/app/%.o: $(FW_APP)/%.c $(APP_HDRS) $(DEV_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) -c $< -o $@

$(APP_DBLS:%=$(BUILD)/doubles/%.o) $(BUILD)/doubles/fake_dvp.o $(BUILD)/doubles/fake_uart_dma.o $(BUILD)/doubles/fake_app_os.o: $(BUILD)/doubles/%.o: doubles/%.c $(DBL_HDRS) $(APP_HDRS) $(DEV_HDRS) $(FW_PLAT)/key_edges.c $(FW_PLAT)/key_edges.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_APP) -c $< -o $@

# ЛР3 (I07): справжній Platform/camera_dvp.c, але з fake_dvp_port.h замість регістрів GPIO
$(BUILD)/plat/camera_dvp.o: $(FW_PLAT)/camera_dvp.c $(FW_PLAT)/platform.h doubles/fake_dvp_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_APP) -DPLATFORM_DVP_FAKE $(COVFLAGS) -c $< -o $@

$(DVP_BIN): unit/test_camera_dvp.c $(DVP_OBJS) $(DBL_OBJS) $(UNITY_OBJ)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) $< $(DVP_OBJS) $(DBL_OBJS) $(UNITY_OBJ) -o $@

# ЛР3: справжній Platform/uart_rx.c, але з fake_uart_rx_port.h замість регістрів DMA
$(BUILD)/plat/uart_rx.o: $(FW_PLAT)/uart_rx.c $(FW_PLAT)/uart_rx.h $(FW_PLAT)/platform.h doubles/fake_uart_rx_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_APP) -DPLATFORM_UART_FAKE $(COVFLAGS) -c $< -o $@

$(UART_BIN): unit/test_uart_rx.c $(UART_OBJS) $(UNITY_OBJ)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) $< $(UART_OBJS) $(UNITY_OBJ) -o $@

# ЛР4 (K06): справжній Platform/key_edges.c
$(BUILD)/plat/key_edges.o: $(FW_PLAT)/key_edges.c $(FW_PLAT)/key_edges.h $(FW_PLAT)/platform.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) -c $< -o $@

$(KEYE_BIN): unit/test_key_edges.c $(KEYE_OBJS) $(UNITY_OBJ)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) $< $(KEYE_OBJS) $(UNITY_OBJ) -o $@

# ЛР4: справжній Platform/uart_tx.c, але з fake_uart_tx_port.h замість регістрів USART2
$(BUILD)/plat/uart_tx.o: $(FW_PLAT)/uart_tx.c $(FW_PLAT)/uart_tx.h doubles/fake_uart_tx_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_APP) -DPLATFORM_UART_FAKE $(COVFLAGS) -c $< -o $@

$(UTX_BIN): unit/test_uart_tx.c $(UTX_OBJS) $(UNITY_OBJ)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) $< $(UTX_OBJS) $(UNITY_OBJ) -o $@

$(BUILD)/ao_host/%.o: doubles/ao_host/%.c $(AO_HDRS) $(APP_HDRS) $(DEV_HDRS) $(DBL_HDRS) $(QP_HOST)/qp_port.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_AO) -c $< -o $@

$(BUILD)/ao/%.o: $(FW_AO)/%.c $(AO_HDRS) $(APP_HDRS) $(DEV_HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_AO) $(COVFLAGS) -c $< -o $@

$(AO_LIB): $(AO_OBJS) $(QP_OBJS) $(APP_OBJS) $(DRV_OBJS) $(DBL_OBJS)
	@rm -f $@
	ar rcs $@ $^

# fake_console — AO_Console для всіх, крім тестів самої Console
$(AO_BINS): $(BUILD)/%: unit/ao/%.c $(AO_LIB) $(AOH_OBJS) $(BUILD)/ao_host/fake_console.o $(UNITY_OBJ)
	$(CC) $(CFLAGS_AO) $(COVFLAGS) $< $(AOH_OBJS) $(if $(filter test_ao_console%,$*),,$(BUILD)/ao_host/fake_console.o) \
	  $(UNITY_OBJ) -Wl,--start-group $(AO_LIB) -Wl,--end-group -o $@

$(UNITY_OBJ): $(UNITY)/unity.c $(UNITY)/unity.h $(UNITY)/unity_internals.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS_VENDOR) -c $< -o $@

# ЛР3 (I09): модуль камери camera.c (сильна SmartLock_CameraRequest) лінкується лише
# в test_camera; решта тестів App/ лишається зі слабкою заглушкою з sl_camera_link.c,
# на яку спираються тести K08 (test_sl_camera_frames, test_sl_integration)
APP_OBJS_camera := $(APP_OBJS) $(BUILD)/app/camera.o $(BUILD)/doubles/fake_app_os.o

# ЛР3 (I10): test_firmware лінкує РІВНО ті App/*.c, що й firmware.mk (wildcard), — єдина
# прошивка на ПК. Новий модуль, якого немає в APP_SRCS, або два модулі з одним сильним
# символом зламають лінкування тут, ще до ARM-збірки.
FW_APP_SRCS := $(sort $(basename $(notdir $(wildcard $(FW_APP)/*.c))))
APP_OBJS_firmware := $(FW_APP_SRCS:%=$(BUILD)/app/%.o) $(APP_DBLS:%=$(BUILD)/doubles/%.o) $(QP_OBJS)

# ЛР5 (K02): тестовий AO на хостовому порті QP/C
APP_OBJS_qp_probe := $(APP_OBJS) $(BUILD)/app/qp_probe.o $(QP_OBJS)

# ЛР4 (K03): test_os_seam бачить виклики шва App ↔ ОС — сильний fake_app_os.o замість слабких
# app_os_weak.c (лише тут; test_app_os лінкується без нього) і власний бекенд журналу
APP_OBJS_os_seam := $(filter-out $(BUILD)/app/storage_ops.o,$(APP_OBJS)) $(BUILD)/doubles/fake_app_os.o

# ЛР4 (K04): test_capture_gate бачить App_CaptureBegin / End і пробудження після вікна
APP_OBJS_capture_gate := $(APP_OBJS) $(BUILD)/doubles/fake_app_os.o

# ЛР4 (K03, C1): test_storage бачить App_LogLock / App_LogUnlock — сильний fake_app_os.o замість слабких
APP_OBJS_storage := $(APP_OBJS) $(BUILD)/doubles/fake_app_os.o

# Тест sl_journal підставляє власний SmartLock_JournalOps() — без storage_ops.o
APP_OBJS_sl_journal := $(filter-out $(BUILD)/app/storage_ops.o,$(APP_OBJS))

.SECONDEXPANSION:
$(APP_BINS): $(BUILD)/test_%: unit/test_%.c $$(or $$(APP_OBJS_$$*),$(APP_OBJS)) $(DRV_OBJS) $(DBL_OBJS) $(UNITY_OBJ) $(wildcard vectors/*.h)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) $< $(or $(APP_OBJS_$*),$(APP_OBJS)) $(DRV_OBJS) $(DBL_OBJS) $(UNITY_OBJ) -o $@

$(HOOKS_WEAK_BIN): unit/test_hooks_weak.c $(HOOKS_WEAK_OBJS) $(DRV_OBJS) $(DBL_OBJS) $(UNITY_OBJ)
	$(CC) $(CFLAGS_APP) $(COVFLAGS) $< $(HOOKS_WEAK_OBJS) $(DRV_OBJS) $(DBL_OBJS) $(UNITY_OBJ) -o $@

$(DRV_BINS): $(BUILD)/test_%: unit/test_%.c $(BUILD)/dev/%.o $$(addprefix $(BUILD)/dev/,$$(addsuffix .o,$$(DRV_DEPS_$$*))) $(DBL_OBJS) $(UNITY_OBJ) $(wildcard vectors/*.h)
	$(CC) $(CFLAGS_OWN) $(COVFLAGS) $< $(BUILD)/dev/$*.o $(addprefix $(BUILD)/dev/,$(addsuffix .o,$(DRV_DEPS_$*))) $(DBL_OBJS) $(UNITY_OBJ) -o $@

# Покриття рахується для шару драйверів і App/: тести і test doubles не входять.
# Підсумок по рядках порівнюється з COV_MIN / COV_MIN_APP; гілки виводяться для звіту.
# Файл без гілок не має рядка "Taken at least once" — тоді рядок звіту
# завершується при переході до наступного файлу.
coverage:
	rm -f $(BUILD)/dev/*.gcda $(BUILD)/app/*.gcda $(BUILD)/plat/*.gcda $(BUILD)/ao/*.gcda
	$(MAKE) unit
	@echo
	@echo "======== coverage: firmware/Devices (gcov, line threshold $(COV_MIN)%)"
	@gcov -n -b -o $(BUILD)/dev $(DRIVERS:%=$(FW_DEV)/%.c) | awk -v min=$(COV_MIN) ' \
	  /^File / { if (keep && got_l && !got_b) printf "\n"; f = $$2; gsub(/\047/, "", f); sub(/.*\//, "", f); \
	    keep = ($$2 ~ /Devices\/[^\/]*\.c\047$$/); got_l = 0; got_b = 0; next } \
	  keep && !got_l && /^Lines executed:/ { p = substr($$2, 10) + 0; n = $$4; got_l = 1; \
	    printf "  %-12s lines %6.2f%% of %4d", f, p, n; hit += p * n / 100; tot += n; next } \
	  keep && !got_b && /^Taken at least once:/ { got_b = 1; \
	    printf "   branches %6.2f%% of %4d\n", substr($$4, 6) + 0, $$6; next } \
	  END { if (keep && got_l && !got_b) printf "\n"; pct = tot ? 100 * hit / tot : 0; \
	    ok = (pct >= min); \
	    printf "  %-12s lines %6.2f%% of %4d -> %s\n", "TOTAL", pct, tot, ok ? "OK" : "BELOW THRESHOLD"; \
	    exit !ok }'
	@echo
	@echo "======== coverage: firmware/App (gcov, line threshold $(COV_MIN_APP)%)"
	@gcov -n -b -o $(BUILD)/app $(APP_SRCS:%=$(FW_APP)/%.c) $(FW_APP)/camera.c | awk -v min=$(COV_MIN_APP) ' \
	  /^File / { if (keep && got_l && !got_b) printf "\n"; f = $$2; gsub(/\047/, "", f); sub(/.*\//, "", f); \
	    keep = ($$2 ~ /App\/[^\/]*\.c\047$$/); got_l = 0; got_b = 0; next } \
	  keep && !got_l && /^Lines executed:/ { p = substr($$2, 10) + 0; n = $$4; got_l = 1; \
	    printf "  %-12s lines %6.2f%% of %4d", f, p, n; hit += p * n / 100; tot += n; next } \
	  keep && !got_b && /^Taken at least once:/ { got_b = 1; \
	    printf "   branches %6.2f%% of %4d\n", substr($$4, 6) + 0, $$6; next } \
	  END { if (keep && got_l && !got_b) printf "\n"; pct = tot ? 100 * hit / tot : 0; \
	    ok = (pct >= min); \
	    printf "  %-12s lines %6.2f%% of %4d -> %s\n", "TOTAL", pct, tot, ok ? "OK" : "BELOW THRESHOLD"; \
	    exit !ok }'
	@echo
	@echo "======== coverage: firmware/Platform/camera_dvp.c, uart_rx.c, key_edges.c, uart_tx.c (gcov, line threshold $(COV_MIN_APP)%)"
	@gcov -n -b -o $(BUILD)/plat $(FW_PLAT)/camera_dvp.c $(FW_PLAT)/uart_rx.c $(FW_PLAT)/key_edges.c $(FW_PLAT)/uart_tx.c | awk -v min=$(COV_MIN_APP) ' \
	  /^File / { if (keep && got_l && !got_b) printf "\n"; f = $$2; gsub(/\047/, "", f); sub(/.*\//, "", f); \
	    keep = ($$2 ~ /Platform\/[^\/]*\.c\047$$/); got_l = 0; got_b = 0; next } \
	  keep && !got_l && /^Lines executed:/ { p = substr($$2, 10) + 0; n = $$4; got_l = 1; \
	    printf "  %-12s lines %6.2f%% of %4d", f, p, n; hit += p * n / 100; tot += n; next } \
	  keep && !got_b && /^Taken at least once:/ { got_b = 1; \
	    printf "   branches %6.2f%% of %4d\n", substr($$4, 6) + 0, $$6; next } \
	  END { if (keep && got_l && !got_b) printf "\n"; pct = tot ? 100 * hit / tot : 0; \
	    ok = (pct >= min); \
	    printf "  %-12s lines %6.2f%% of %4d -> %s\n", "TOTAL", pct, tot, ok ? "OK" : "BELOW THRESHOLD"; \
	    exit !ok }'
	@echo
	@echo "======== coverage: firmware/App/ao (gcov, line threshold $(COV_MIN_APP)%)"
	@gcov -n -b -o $(BUILD)/ao $(AO_SRCS:%=$(FW_AO)/%.c) | awk -v min=$(COV_MIN_APP) ' \
	  /^File / { if (keep && got_l && !got_b) printf "\n"; f = $$2; gsub(/\047/, "", f); sub(/.*\//, "", f); \
	    keep = ($$2 ~ /App\/ao\/[^\/]*\.c\047$$/); got_l = 0; got_b = 0; next } \
	  keep && !got_l && /^Lines executed:/ { p = substr($$2, 10) + 0; n = $$4; got_l = 1; \
	    printf "  %-12s lines %6.2f%% of %4d", f, p, n; hit += p * n / 100; tot += n; next } \
	  keep && !got_b && /^Taken at least once:/ { got_b = 1; \
	    printf "   branches %6.2f%% of %4d\n", substr($$4, 6) + 0, $$6; next } \
	  END { if (keep && got_l && !got_b) printf "\n"; pct = tot ? 100 * hit / tot : 0; \
	    ok = (pct >= min); \
	    printf "  %-12s lines %6.2f%% of %4d -> %s\n", "TOTAL", pct, tot, ok ? "OK" : "BELOW THRESHOLD"; \
	    exit !ok }'

clean:
	rm -rf $(BUILD)
	$(MAKE) -C periph_check clean
