.RECIPEPREFIX := >

CC = gcc
CFLAGS = -std=c99 -Wall -Wextra -O2 -DSIM -DMPLAB_SIM_DEMO
LDLIBS = -lm

TARGET = kiln_demo

SOURCES = app.c bus.c flash_log.c sensors.c hal_sim.c
HEADERS = app.h bus.h flash_log.h sensors.h hal.h sim_pins.h

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(SOURCES) $(HEADERS)
>$(CC) $(CFLAGS) $(SOURCES) -o $(TARGET) $(LDLIBS)

run: $(TARGET)
>./$(TARGET)

clean:
>rm -f $(TARGET)
