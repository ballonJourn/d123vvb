# Host tests for ble_navi. Needs only gcc. cJSON comes from the SDK tree.
FW    := ..
# the cJSON the firmware links (helloworld app); SDK copy: make CJSON=../../cJSON-1.7.16
CJSON ?= ../../../../application/rt-thread/helloworld/third/json
CFLAGS := -O1 -g -Wall -Wextra -Werror -std=c99 -D_POSIX_C_SOURCE=199309L \
          -fsanitize=address,undefined -fno-sanitize-recover=all -I$(FW) -I$(CJSON) -Ishim

erya: erya_test
	./erya_test $(JPG)

erya_test: erya_test.c $(FW)/erya_proto.c $(FW)/erya_json.c $(FW)/erya_proto.h $(CJSON)/cJSON.c
	$(CC) $(CFLAGS) erya_test.c $(FW)/erya_proto.c $(FW)/erya_json.c $(CJSON)/cJSON.c -o $@

clean:
	rm -f erya_test erya_replay h4_fuzz pic_stats_test pic_tune_test pic_dump_test pic_capture_test pic_quality_test pic_enh_test
.PHONY: erya clean

# picture rate window (pic_stats.c)
pic: pic_stats_test
	./pic_stats_test
pic_stats_test: pic_stats_test.c $(FW)/pic_stats.c $(FW)/pic_stats.h
	$(CC) $(CFLAGS) pic_stats_test.c $(FW)/pic_stats.c -o $@
.PHONY: pic

# picture size tuner against a simulated phone (pic_tune.c)
tune: pic_tune_test
	./pic_tune_test
pic_tune_test: pic_tune_test.c $(FW)/pic_tune.c $(FW)/pic_tune.h $(FW)/pic_stats.c
	$(CC) $(CFLAGS) pic_tune_test.c $(FW)/pic_tune.c $(FW)/pic_stats.c -o $@
.PHONY: tune

# web/erya_sender.js -> firmware engine interop (needs node)
JPG ?= ../web/sample_nav.jpg
erya_replay: erya_replay.c $(FW)/erya_proto.c $(FW)/erya_json.c $(FW)/erya_proto.h
	$(CC) $(CFLAGS) erya_replay.c $(FW)/erya_proto.c $(FW)/erya_json.c $(CJSON)/cJSON.c -o $@
erya-web: erya_replay
	node erya_js_test.mjs $(JPG) /tmp/erya_web_writes.bin
	./erya_replay /tmp/erya_web_writes.bin $(JPG)
.PHONY: erya-web

# web/erya.html + erya_app.js clicked through in jsdom with a fake BLE device,
# then every recorded write replayed into the firmware engine.
# One-time: npm i --prefix . jsdom@24 @napi-rs/canvas
erya-ui: erya_replay
	node erya_web_ui_test.mjs /tmp/erya_ui_writes.bin /tmp/erya_ui_last.jpg
	./erya_replay /tmp/erya_ui_writes.bin /tmp/erya_ui_last.jpg
.PHONY: erya-ui

# patched nimble hci_h4.c under random UART byte loss (ASan/UBSan): no assert,
# no leak, full resync on a clean stream
NIMBLE := ../../nimble
h4_fuzz: h4_fuzz.c $(NIMBLE)/nimble/transport/common/hci_h4/src/hci_h4.c
	$(CC) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Ih4_shim \
	  -I$(NIMBLE)/nimble/transport/common/hci_h4/include h4_fuzz.c \
	  $(NIMBLE)/nimble/transport/common/hci_h4/src/hci_h4.c -o $@
h4: h4_fuzz
	./h4_fuzz
.PHONY: h4

# picture as console text (pic_dump.c) and its PC decoder (pic_dump_decode.py):
# a log with one line cut by another thread, one lost and one changed must
# report exactly those three lines; a second dump of them completes the picture
dump: pic_dump_test
	./pic_dump_test
	python3 pic_dump_selftest.py
pic_dump_test: pic_dump_test.c $(FW)/pic_dump.c $(FW)/pic_dump.h
	$(CC) $(CFLAGS) pic_dump_test.c $(FW)/pic_dump.c -o $@
.PHONY: dump

# "ble_navi save" / "dump" state machine and the text it prints, decoded on the PC
capture: pic_capture_test
	./pic_capture_test > /tmp/pic_capture_test.out
	python3 pic_capture_selftest.py
pic_capture_test: pic_capture_test.c $(FW)/pic_capture.c $(FW)/pic_capture.h $(FW)/pic_dump.c
	$(CC) $(CFLAGS) pic_capture_test.c $(FW)/pic_capture.c $(FW)/pic_dump.c -o $@
.PHONY: capture

# the offline study tool (needs python3 with pillow, numpy, scikit-image)
study:
	python3 jpeg_rd_selftest.py
	python3 jpeg_rd_study.py --synthetic --sizes 352x208 --q 120 --post none,deblock --up bilinear > /dev/null
.PHONY: study

# the JPEG quality read from the quantisation table (pic_stats.c) against what libjpeg wrote
quality: pic_quality_test
	python3 pic_quality_gen.py /tmp/pq
	./pic_quality_test 1 /tmp/pq_1.jpg 10 /tmp/pq_10.jpg 20 /tmp/pq_20.jpg 40 /tmp/pq_40.jpg 50 /tmp/pq_50.jpg 60 /tmp/pq_60.jpg 80 /tmp/pq_80.jpg 95 /tmp/pq_95.jpg 100 /tmp/pq_100.jpg 80 /tmp/pq_422.jpg 60 /tmp/pq_gray.jpg -1 /tmp/pq_custom.jpg
pic_quality_test: pic_quality_test.c $(FW)/pic_stats.c $(FW)/pic_stats.h
	$(CC) $(CFLAGS) pic_quality_test.c $(FW)/pic_stats.c -o $@
.PHONY: quality

# the in-place picture enhancer (pic_enh.c) against a plain whole-picture version of it
enh: pic_enh_test
	./pic_enh_test
pic_enh_test: pic_enh_test.c $(FW)/pic_enh.c $(FW)/pic_enh.h
	$(CC) $(CFLAGS) pic_enh_test.c $(FW)/pic_enh.c -o $@
.PHONY: enh
