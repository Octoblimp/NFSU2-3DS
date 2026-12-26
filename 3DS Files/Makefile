#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

# GNU Make's $(notdir ...)/$(dir ...)/etc. are whitespace-list based, so this
# Makefile (like all devkitPro templates) cannot be invoked from a path
# containing a space -- $(notdir $(CURDIR)) silently returns garbage and the
# top-level/recursive-build detection below breaks. If this project's path
# has a space in it (at the least "3DS Files" does), build via
# tools/build_cia.ps1 (subst's a temporary space-free drive letter around the build) or
# `subst Z: "<path to 3DS Files>"` by hand, then run make from Z:\.
ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# DATA is a list of directories containing data files
# INCLUDES is a list of directories containing header files
# ROMFS is the directory which contains the RomFS, relative to the Makefile
# APP_TITLE/APP_DESCRIPTION/APP_AUTHOR are stored in the SMDH file
#---------------------------------------------------------------------------------
TARGET		:=	NFSU2-3DS
BUILD		:=	build
SOURCES		:=	source source/vp6
DATA		:=	data
INCLUDES	:=	include
# No ROMFS -- the CIA/.3dsx is engine-only and ships with zero game data.
# Real game assets live in an external directory on the SD card, pointed to
# by nfsu2_config.txt at runtime (see source/main.c).
ROMFS		:=

# The names in the SMDH. The installer shows the short title, but the HOME Menu's
# bubble shows the long description over the publisher. A description that is empty or
# only repeats the title leaves just the publisher in the bubble, so it needs text of
# its own.
APP_TITLE		:= Need for Speed: Underground 2
APP_DESCRIPTION	:= Need for Speed: Underground 2 PC Game Port to Nintendo 3DS
APP_AUTHOR		:= Octoblimp
# makerom -ver packs MAJOR.MINOR.MICRO as (MAJOR << 10) | (MINOR << 4) | MICRO.
APP_VERSION_MAJOR	:= 1
APP_VERSION_MINOR	:= 0
# Raise the version when the SMDH text or icon changes: the HOME Menu only takes the
# new ones with a new version.
# MINOR has 6 bits (0..63), MICRO 4 (0..15).
APP_VERSION_MICRO	:= 7

# The HOME Menu banner (a spinning 3D logo, CGFX), its stereo sound and the
# icon, made from the PC data by tools/make_banner.py (build_cia.ps1 runs it
# first) and committed in meta/nfsu2. Without them, the old flat placeholders.
ifneq ($(wildcard meta/nfsu2/banner.cgfx),)
BANNER_ART	:= -ci meta/nfsu2/banner.cgfx -a meta/nfsu2/banner.wav
ICON		:= meta/nfsu2/icon.png
else
BANNER_ART	:= -i meta/banner.png -a meta/silence.wav
endif
BANNER_ICON	:= $(if $(ICON),$(ICON),meta/icon.png)

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

CFLAGS	:=	-g -Wall -O3 -mword-relocations \
			-ffunction-sections \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++11

ASFLAGS	:=	-g $(ARCH)
# Do not raise the .3dsx stack with -Wl,--defsym,__stacksize__=... here: 3dsxtool takes
# that literal for a relocation and dies with "Relocation to invalid address!". The .3dsx
# keeps libctru's 32KB default and meta/app.rsf's StackSize covers the CIA, so large
# buffers must stay off the main thread's stack (see texpack.c's s_active[]).
#
# The --wrap flags put the port's own versions in front of library calls:
#   linearAlloc, linearMemAlign, linearFree   the world's own arena (source/linarena.h)
#   fread             keeps the loading screen moving (source/loadpump.h)
#   C3D_FrameBegin, C3D_FrameEnd   frame pacing on the present (source/framepace.h)
#   fopen, fclose, stat   data mods from GameDir/mods (source/modfs.h)
#   GSPGPU_FlushDataCache   cleans the cache without asking GSP (source/cacheflush.h)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) \
		-Wl,--wrap=linearAlloc,--wrap=linearMemAlign,--wrap=linearFree,--wrap=fread \
		-Wl,--wrap=C3D_FrameBegin,--wrap=C3D_FrameEnd \
		-Wl,--wrap=fopen,--wrap=fclose,--wrap=stat \
		-Wl,--wrap=GSPGPU_FlushDataCache

LIBS	:= -lcitro2d -lcitro3d -lctru -lz -lm

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(CTRULIB) $(PORTLIBS)

#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))
PICAFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.v.pica)))
# The in-world programs share one shader blob, worldsh. citro3d uploads a program's code
# whenever the blob it comes from changes, so separate blobs would cost an upload on most
# program switches in a frame. Keep the order the same as source/shaders.h's ShaderId.
export SHADER_GROUP := scene scenehl scenerf carsh carenv car envmap particle post carge
PICAFILES	:=	$(filter-out $(addsuffix .v.pica,$(SHADER_GROUP)),$(PICAFILES))

#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
#---------------------------------------------------------------------------------
	export LD	:=	$(CC)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
	export LD	:=	$(CXX)
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

export OFILES_SOURCES 	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES)) $(PICAFILES:.v.pica=.shbin.o) worldsh.shbin.o

export OFILES := $(OFILES_BIN) $(OFILES_SOURCES)

export HFILES	:=	$(addsuffix .h,$(subst .,_,$(BINFILES))) $(PICAFILES:.v.pica=_shbin.h) worldsh_shbin.h

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export _3DSXDEPS	:=	$(if $(NO_SMDH),,$(OUTPUT).smdh)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.png)
	ifneq (,$(findstring $(TARGET).png,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).png
	else
		ifneq (,$(findstring icon.png,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.png
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_SMDH)),)
	export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
endif

ifneq ($(ROMFS),)
	export _3DSXFLAGS += --romfs=$(CURDIR)/$(ROMFS)
endif

.PHONY: all clean cia

#---------------------------------------------------------------------------------
all: $(BUILD) $(DEPSDIR)
	@$(MAKE) --no-print-directory -C "$(BUILD)" -f "$(CURDIR)/Makefile"

$(BUILD):
	@mkdir -p "$@"

ifneq ($(DEPSDIR),$(BUILD))
$(DEPSDIR):
	@mkdir -p "$@"
endif

#---------------------------------------------------------------------------------
# CIA packaging. makerom and bannertool aren't in devkitPro's package repos, so
# prebuilt binaries live in tools/3ds-bin. Needs meta/app.rsf (makerom) and the banner
# and icon art chosen above (bannertool).
#---------------------------------------------------------------------------------
MAKEROM		:= $(TOPDIR)/../tools/3ds-bin/makerom.exe
BANNERTOOL	:= $(TOPDIR)/../tools/3ds-bin/bannertool.exe

cia: all
	@"$(BANNERTOOL)" makebanner $(BANNER_ART) -o meta/banner.bnr
	@"$(BANNERTOOL)" makesmdh -s "$(APP_TITLE)" -l "$(if $(APP_DESCRIPTION),$(APP_DESCRIPTION), )" -p "$(APP_AUTHOR)" -i $(BANNER_ICON) -o meta/icon.icn
	@"$(MAKEROM)" -f cia -o "$(TARGET).cia" -DAPP_ENCRYPTED=false -target t \
		-elf "$(OUTPUT).elf" -icon meta/icon.icn -banner meta/banner.bnr \
		-ver $$(( ($(APP_VERSION_MAJOR) << 10) | ($(APP_VERSION_MINOR) << 4) | $(APP_VERSION_MICRO) )) \
		-rsf meta/app.rsf
	@echo built ... $(TARGET).cia

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr "$(BUILD)" "$(TARGET).3dsx" "$(OUTPUT).smdh" "$(TARGET).elf" "$(TARGET).cia" meta/banner.bnr meta/icon.icn

#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
$(OUTPUT).3dsx	:	$(OUTPUT).elf $(_3DSXDEPS)

$(OFILES_SOURCES) : $(HFILES)

$(OUTPUT).elf	:	$(OFILES)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o	%_bin.h :	%.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

#---------------------------------------------------------------------------------
# citro2d .bcfnt glyph atlases: the UI fonts in data/, made with devkitPro's mkbcfnt.
#---------------------------------------------------------------------------------
%.bcfnt.o	%_bcfnt.h :	%.bcfnt
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

#---------------------------------------------------------------------------------
# PICA200 shader compilation (picasso + bin2s), same pattern as devkitPro's
# own citro3d examples (graphics/gpu/*/Makefile) -- .v.pica compiles straight
# to .shbin.o + _shbin.h in one step, skipping an intermediate .shbin Make
# target (which conflicts with 3ds_rules' own %.shbin pattern rule and
# produces a bogus "circular dependency" from make).
#---------------------------------------------------------------------------------
define shader-as
	$(eval CURBIN := $*.shbin)
	echo "$(CURBIN).o: $< $1" > $(DEPSDIR)/$*.shbin.d
	echo "extern const u8" `(echo $(CURBIN) | tr . _)`"_end[];" > `(echo $(CURBIN) | tr . _)`.h
	echo "extern const u8" `(echo $(CURBIN) | tr . _)`"[];" >> `(echo $(CURBIN) | tr . _)`.h
	echo "extern const u32" `(echo $(CURBIN) | tr . _)`_size";" >> `(echo $(CURBIN) | tr . _)`.h
	picasso -o $(CURBIN) $1
	bin2s $(CURBIN) | $(AS) -o $*.shbin.o
endef

%.shbin.o %_shbin.h : %.v.pica
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(call shader-as,$<)

# The shared blob: every SHADER_GROUP source, in that order, one DVLE each.
worldsh.shbin.o worldsh_shbin.h : $(addsuffix .v.pica,$(SHADER_GROUP))
#---------------------------------------------------------------------------------
	@echo worldsh.shbin
	@echo "extern const u8 worldsh_shbin_end[];" > worldsh_shbin.h
	@echo "extern const u8 worldsh_shbin[];" >> worldsh_shbin.h
	@echo "extern const u32 worldsh_shbin_size;" >> worldsh_shbin.h
	@picasso -o worldsh.shbin $^
	@bin2s worldsh.shbin | $(AS) -o worldsh.shbin.o

-include $(DEPSDIR)/*.d

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
