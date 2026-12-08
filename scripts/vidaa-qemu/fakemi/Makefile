CROSS ?= arm-linux-gnueabihf-
MI_HEADER_DIR ?= /home/uni/mi_includes/mi_header

all: libfakemi.so libsoftosd.so

libfakemi.so: fake_mi.c
	$(CROSS)gcc -shared -fPIC -o $@ $<

stubs.S: gen_osd_stubs.py $(MI_HEADER_DIR)/mi_osd.h
	python3 gen_osd_stubs.py $(MI_HEADER_DIR)/mi_osd.h $@

soft_osd.o: soft_osd.c
	$(CROSS)gcc -O2 -fPIC -I$(MI_HEADER_DIR) -c $< -o $@

stubs.o: stubs.S
	$(CROSS)gcc -c $< -o $@

libsoftosd.so: soft_osd.o stubs.o
	$(CROSS)gcc -shared -o $@ $^

clean:
	rm -f libfakemi.so libsoftosd.so soft_osd.o stubs.o stubs.S
