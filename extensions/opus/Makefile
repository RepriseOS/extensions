# SPDX-License-Identifier: GPL-3.0-only
main_SOURCES := main.c ../shared/codec_module.c
# The decoder module loads with the first file that plays.
decoder_SOURCES := decoder.c ../shared/ogg/ogg.c
# libopus's fixed-point maths uses ARMv5E multiplies in inline assembly, which
# Thumb cannot encode, and its kernels under celt/arm and silk/arm are ARM
# assembly.
decoder_ARM_SOURCES := \
    oggopus.c libopus/celt/bands.c \
    libopus/celt/celt.c \
    libopus/celt/celt_decoder.c \
    libopus/celt/celt_lpc.c \
    libopus/celt/cwrs.c \
    libopus/celt/entcode.c \
    libopus/celt/entdec.c \
    libopus/celt/entenc.c \
    libopus/celt/kiss_fft.c \
    libopus/celt/laplace.c \
    libopus/celt/mathops.c \
    libopus/celt/mdct.c \
    libopus/celt/pfa.c \
    libopus/celt/modes.c \
    libopus/celt/pitch.c \
    libopus/celt/quant_bands.c \
    libopus/celt/rate.c \
    libopus/celt/vq.c \
    libopus/silk/bwexpander_32.c \
    libopus/silk/bwexpander.c \
    libopus/silk/CNG.c \
    libopus/silk/code_signs.c \
    libopus/silk/dec_API.c \
    libopus/silk/decode_core.c \
    libopus/silk/decode_frame.c \
    libopus/silk/decode_indices.c \
    libopus/silk/decode_parameters.c \
    libopus/silk/decode_pitch.c \
    libopus/silk/decode_pulses.c \
    libopus/silk/decoder_set_fs.c \
    libopus/silk/gain_quant.c \
    libopus/silk/init_decoder.c \
    libopus/silk/lin2log.c \
    libopus/silk/log2lin.c \
    libopus/silk/LPC_analysis_filter.c \
    libopus/silk/LPC_fit.c \
    libopus/silk/LPC_inv_pred_gain.c \
    libopus/silk/NLSF2A.c \
    libopus/silk/NLSF_decode.c \
    libopus/silk/NLSF_stabilize.c \
    libopus/silk/NLSF_unpack.c \
    libopus/silk/NLSF_VQ_weights_laroia.c \
    libopus/silk/pitch_est_tables.c \
    libopus/silk/PLC.c \
    libopus/silk/resampler.c \
    libopus/silk/resampler_private_AR2.c \
    libopus/silk/resampler_private_down_FIR.c \
    libopus/silk/resampler_private_IIR_FIR.c \
    libopus/silk/resampler_private_up2_HQ.c \
    libopus/silk/resampler_rom.c \
    libopus/silk/shell_coder.c \
    libopus/silk/sort.c \
    libopus/silk/stereo_decode_pred.c \
    libopus/silk/stereo_MS_to_LR.c \
    libopus/silk/sum_sqr_shift.c \
    libopus/silk/table_LSF_cos.c \
    libopus/silk/tables_gain.c \
    libopus/silk/tables_LTP.c \
    libopus/silk/tables_NLSF_CB_NB_MB.c \
    libopus/silk/tables_NLSF_CB_WB.c \
    libopus/silk/tables_other.c \
    libopus/silk/tables_pitch_lag.c \
    libopus/silk/tables_pulses_per_block.c \
    libopus/opus.c \
    libopus/opus_decoder.c \
    libopus/celt/arm/kiss_fft_armv5e_asm.S \
    libopus/celt/arm/mdct_armv5e_asm.S \
    libopus/celt/arm/pfa_armv5e_asm.S \
    libopus/celt/arm/pitch_armv5e_asm.S \
    libopus/celt/arm/comb_filter_armv5e_asm.S \
    libopus/celt/arm/denorm_armv5e_asm.S \
    libopus/celt/arm/exp_rotation1_armv5e_asm.S \
    libopus/celt/arm/haar1_armv5e_asm.S \
    libopus/celt/arm/normres_armv5e_asm.S \
    libopus/celt/arm/deemph_armv5e_asm.S \
    libopus/silk/arm/resampler_armv5e_asm.S
# Each function and object in its own section, so --gc-sections drops what the
# decoder never calls, among it the 26 KB static decoder of
# opus_decoder_create.
# RV_LIBC_ARM: CELT moves its history and copies bands through memmove and memcpy on every frame.
EXTRA_CFLAGS := -I../shared -DRV_LIBC_ARM -I../shared/ogg -Iinclude -Ilibopus -Ilibopus/celt -Ilibopus/silk -DHAVE_CONFIG_H \
    -ffunction-sections -fdata-sections
# Set OPUS_SM1_Q12=0 for packed stereo comparisons on hardware.
ifeq ($(OPUS_SM1_DEEMPHASIS),1)
decoder_ARM_SOURCES += sm1_packet.c
EXTRA_CFLAGS += -DOPUS_SM1_Q12 -DOPUS_SM1_DEEMPHASIS
else ifneq ($(OPUS_SM1_Q12),0)
EXTRA_CFLAGS += -DOPUS_SM1_Q12
endif
include $(or $(SDK),$(error set SDK to an unpacked RVX SDK))/rv.mk
# libopus as Rockbox ships it, warnings included.
$(OUT)/decoder-arm/libopus/%.o: ARM_CFLAGS += -w

opus_o2 := $(OUT)/decoder-arm/oggopus.c.o $(OUT)/decoder-arm/libopus/celt/celt_decoder.c.o
opus_o3 := $(addprefix $(OUT)/decoder-arm/libopus/celt/,bands.c.o vq.c.o entdec.c.o)
$(opus_o2): ARM_CFLAGS += -O2
$(opus_o3): ARM_CFLAGS += -O3
$(opus_o2) $(opus_o3): Makefile


ifeq ($(OPUS_SM1_DEEMPHASIS),1)
X17 ?= x17
$(OUT)/opus.x17i: sm1/opus.sm | $(OUT)
	$(X17) image $< -o $@
$(OUT)/opus.inc: $(OUT)/opus.x17i ../codec/sm1/image.py
	$(PYTHON) ../codec/sm1/image.py $< $@.new && mv $@.new $@
$(OUT)/decoder-arm/sm1_packet.c.o: ARM_CFLAGS += -I$(OUT) -O2
$(OUT)/decoder-arm/sm1_packet.c.o: $(OUT)/opus.inc Makefile
endif
