TARGET = DreamDrift3D
OBJS = main.o

INCDIR =
CFLAGS = -O2 -G0 -Wall -D_PSP_FW_VERSION=600
CXXFLAGS = $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS = $(CFLAGS)

LIBDIR =
LDFLAGS =
STDLIBS = -lpspgu -lpspgum -lpspaudiolib -lpspaudio -lm -lc

EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Dream Drift 3D

PSPSDK=$(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
