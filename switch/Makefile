#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
# Vidiio for Nintendo Switch (homebrew NRO)
#
# TARGET    : output name (vidiio.nro)
# BUILD     : directory where object files go
# SOURCES   : directories scanned for .c/.cpp/.s (tests/ is outside these, so the host
#             tests are never compiled into the NRO)
# ROMFS     : files exposed under romfs:/ at runtime (the UI font)
#---------------------------------------------------------------------------------
TARGET      :=  vidiio
BUILD       :=  build
SOURCES     :=  source source/core source/nx
DATA        :=
INCLUDES    :=  source
ROMFS       :=  romfs
APP_TITLE   :=  Vidiio
APP_AUTHOR  :=  ominix
APP_VERSION :=  1.0.0
ICON        :=  icon.jpg

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH    :=  -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

PKG_CONFIG  :=  $(PREFIX)pkg-config
PKG_CFLAGS  :=  $(shell $(PKG_CONFIG) --cflags mpv sdl2 SDL2_ttf libcurl)
PKG_LIBS    :=  $(shell $(PKG_CONFIG) --libs mpv sdl2 SDL2_ttf libcurl)

CFLAGS  :=  -g -Wall -O2 -ffunction-sections -fdata-sections \
            $(ARCH) $(DEFINES)

# Recursive (=) so $(INCLUDE) is expanded when the compile rules run, after it is exported.
CFLAGS  +=  -D__SWITCH__ $(INCLUDE) -I$(PORTLIBS)/include -I$(PORTLIBS)/include/SDL2 $(PKG_CFLAGS)

# TMDB v3 key for the anime title fallback (used only when Cinemeta search finds no match).
# It is the same key as the Android build (app/build.gradle.kts); set TMDB_API_KEY to build
# with another key. An empty value turns the fallback off.
TMDB_API_KEY ?=  $(shell sed -n 's/^.*"\([0-9a-f]\{32\}\)"[[:space:]]*$$/\1/p' $(TOPDIR)/../app/build.gradle.kts 2>/dev/null | head -n 1)
ifneq ($(strip $(TMDB_API_KEY)),)
CFLAGS  +=  -DVIDIIO_TMDB_API_KEY=\"$(TMDB_API_KEY)\"
endif

CXXFLAGS =  $(CFLAGS) -std=gnu++17

ASFLAGS :=  -g $(ARCH)
LDFLAGS  =  -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--wrap=getaddrinfo -Wl,-Map,$(notdir $*.map)

LIBS    :=  $(PKG_LIBS) -lmbedtls -lmbedx509 -lmbedcrypto -lz -lwebp -lpthread -lnx -lm

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS :=  $(PORTLIBS) $(LIBNX)

#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT   :=  $(CURDIR)/$(TARGET)
export TOPDIR   :=  $(CURDIR)

export VPATH    :=  $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
                    $(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR  :=  $(CURDIR)/$(BUILD)

CFILES      :=  $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES    :=  $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES      :=  $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES    :=  $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
#---------------------------------------------------------------------------------
export LD   :=  $(CC)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
export LD   :=  $(CXX)
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

export OFILES_BIN   :=  $(addsuffix .o,$(BINFILES))
export OFILES_SRC   :=  $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES       :=  $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN   :=  $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE  :=  $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                    $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                    -I$(CURDIR)/$(BUILD)

export LIBPATHS :=  $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(CONFIG_JSON)),)
    jsons := $(wildcard *.json)
ifneq (,$(findstring $(TARGET).json,$(jsons)))
        export APP_JSON := $(TOPDIR)/$(TARGET).json
    else
        ifneq (,$(findstring config.json,$(jsons)))
            export APP_JSON := $(TOPDIR)/config.json
        endif
    endif
else
    export APP_JSON := $(TOPDIR)/$(CONFIG_JSON)
endif

ifeq ($(strip $(ICON)),)
    icons := $(wildcard *.jpg)
    ifneq (,$(findstring $(TARGET).jpg,$(icons)))
        export APP_ICON := $(TOPDIR)/$(TARGET).jpg
    else
        ifneq (,$(findstring icon.jpg,$(icons)))
            export APP_ICON := $(TOPDIR)/icon.jpg
        endif
    endif
else
    export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
endif

ifneq ($(APP_TITLEID),)
export NACPFLAGS += --titleid=$(APP_TITLEID)
endif

ifneq ($(ROMFS),)
export NROFLAGS += --romfsdir=$(CURDIR)/$(ROMFS)
endif

.PHONY: $(BUILD) clean all anime

#---------------------------------------------------------------------------------
all: $(BUILD)

# Vidiio Anime emblem: source/nx/logo_anime.cpp embeds icon_anime.jpg as the boot screen and
# Home header emblem (see source/nx/logo_anime.h). It is regenerated from the icon with
# scripts/embed-anime-logo.sh (od + awk only, so it runs in the devkitPro containers and in
# Git Bash on Windows), so the bytes inside the NRO cannot drift from the icon.
ANIME_LOGO_JPG :=  icon_anime.jpg
ANIME_LOGO_CPP :=  source/nx/logo_anime.cpp
ANIME_LOGO_SH  :=  scripts/embed-anime-logo.sh

# File rule for direct and incremental builds: the generated file depends on the icon and
# on the generator script.
$(ANIME_LOGO_CPP): $(ANIME_LOGO_JPG) $(ANIME_LOGO_SH)
	@sh $(ANIME_LOGO_SH) "$(ANIME_LOGO_JPG)" "$(ANIME_LOGO_CPP)"

# The anime build always checks the emblem first: a fresh "git checkout" gives the icon and
# the generated file the same timestamp, so the date check above cannot see an icon change
# on its own. The script compares the content and only rewrites the file when it differs.
.PHONY: anime-logo
anime-logo:
	@sh $(ANIME_LOGO_SH) "$(ANIME_LOGO_JPG)" "$(ANIME_LOGO_CPP)"

# Switch-only anime edition: the same sources with -DVIDIIO_ANIME_EDITION=1
# (Home with One Pace/Trending/Popular shelves, Anime section, anime + One Pace search,
# 4 extra themes) -> vidiio-anime.nro. The emblem check above refreshes the embedded
# logo_anime.cpp from icon_anime.jpg before the sub-make compiles it.
anime: anime-logo
	@$(MAKE) --no-print-directory TARGET=vidiio-anime BUILD=build-anime \
		APP_TITLE="Vidiio Anime" ICON=icon_anime.jpg DEFINES="-DVIDIIO_ANIME_EDITION=1"

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
ifeq ($(strip $(APP_JSON)),)
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf
else
	@rm -fr $(BUILD) $(TARGET).nsp $(TARGET).nso $(TARGET).npdm $(TARGET).elf
endif

#---------------------------------------------------------------------------------
else
.PHONY: all

DEPENDS :=  $(OFILES:.o=.d)

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
ifeq ($(strip $(APP_JSON)),)

all :   $(OUTPUT).nro

ifeq ($(strip $(NO_NACP)),)
$(OUTPUT).nro   :   $(OUTPUT).elf $(OUTPUT).nacp
else
$(OUTPUT).nro   :   $(OUTPUT).elf
endif

else

all :   $(OUTPUT).nsp

$(OUTPUT).nsp   :   $(OUTPUT).nso $(OUTPUT).npdm

$(OUTPUT).nso   :   $(OUTPUT).elf

endif

$(OUTPUT).elf   :   $(OFILES)

$(OFILES_SRC)   :   $(HFILES_BIN)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o %_bin.h :   %.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
