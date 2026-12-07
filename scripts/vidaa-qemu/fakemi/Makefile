CROSS ?= arm-linux-gnueabihf-

all: libfakemi.so

libfakemi.so: fake_mi.c
	$(CROSS)-gcc -shared -fPIC -o $@ $<

clean:
	rm -f libfakemi.so
