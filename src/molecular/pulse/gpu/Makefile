NVCC ?= nvcc
HOSTCXX ?= g++-12
# PTX lets the driver specialize the kernels for the installed GPU.
ARCH ?= compute_80
TARGET ?= gpu.so

$(TARGET): adaptive.cu ../monitor.hpp
	$(NVCC) -O3 -std=c++17 -ccbin $(HOSTCXX) -arch=$(ARCH) -code=$(ARCH) \
	    -Xcompiler -fPIC -shared adaptive.cu -o $@ -lcufft
