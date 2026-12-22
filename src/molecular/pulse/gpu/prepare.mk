# Build separately from the solver so the archived solver benchmark remains reproducible.
NVCC ?= nvcc
HOSTCXX ?= g++-12
ARCH ?= compute_80
TARGET ?= prepare.so

$(TARGET): inputs.cu near.cu fields.cu db17.cuh prepare.mk
	$(NVCC) -O3 --fmad=false -std=c++17 -ccbin $(HOSTCXX) -arch=$(ARCH) -code=$(ARCH) \
	    -Xcompiler -fPIC -shared inputs.cu near.cu fields.cu -o $@ -lcufft
