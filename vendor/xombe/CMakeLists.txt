set(xombe_sources
    src/common/bits.c
    src/common/cquant.c
    src/common/params.c
    src/common/tone_table.c
    src/common/version.c
    src/common/voicing.c
    src/dsp/biquad.c
    src/dsp/fft.c
    src/dsp/lcg.c
    src/dsp/window.c
    src/tables/cq_q15_tables.c
    src/tables/dsp_tables.c
    src/tables/tables.c
    src/dec/conceal.c
    src/dec/decoder.c
    src/dec/dkern_float.c
    src/dec/enhance.c
    src/dec/smooth.c
    src/dec/synth_tone.c
    src/dec/synth_unvoiced.c
    src/dec/synth_voiced.c
    src/enc/ambe2_enc.c
    src/enc/analysis.c
    src/enc/comfort.c
    src/enc/encoder.c
    src/enc/frontend.c
    src/enc/kern_float.c
    src/enc/ns.c
    src/enc/pitch.c
    src/enc/quant.c
    src/enc/tone_detect.c
    src/enc/vad.c
    src/enc/voicing_metric.c
    src/fec/golay.c
    src/fec/interleave.c
    src/fec/pn.c
    src/fec/stats.c
)

idf_component_register(
    SRCS ${xombe_sources}
    INCLUDE_DIRS include
    PRIV_INCLUDE_DIRS src
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -std=c99
    -O2
    -ffp-contract=off
    -Wno-unused-function
)
