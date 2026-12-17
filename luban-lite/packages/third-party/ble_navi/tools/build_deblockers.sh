#!/bin/sh
# build_deblockers.sh [out_dir] - build the two JPEG deblockers jpeg_rd_study.py can use
#   knusperli  (google/knusperli, Apache-2.0)            -> out_dir/knusperli
#   jpegqs     (ilyakurdyukov/jpeg-quantsmooth, LGPL-2.1) -> out_dir/jpegqs
# Needs: git, g++, make, cmake (pip install cmake), network to github.com.
# libjpeg-turbo 3.0.3 is built static without SIMD for jpegqs; knusperli is
# compiled by hand (its Bazel build pulls lodepng, so this clones that too).
# Then:  PATH=<out_dir>:$PATH python3 jpeg_rd_study.py ... --post none,knusperli,jpegqs
set -e
OUT=$(mkdir -p "${1:-$PWD/deblockers}" && cd "${1:-$PWD/deblockers}" && pwd)
W=$(mktemp -d)
cd "$W"

git clone -q --depth 1 https://github.com/google/knusperli knus
git clone -q --depth 1 https://github.com/lvandeve/lodepng lodepng
( cd knus && g++ -std=c++17 -O2 -I. -I../lodepng decode.cc jpeg_data.cc jpeg_data_decoder.cc \
    jpeg_data_reader.cc jpeg_huffman_decode.cc idct.cc dct_double.cc quantize.cc output_image.cc \
    preprocess_downsample.cc gamma_correct.cc ../lodepng/lodepng.cpp -o "$OUT/knusperli" )

git clone -q --depth 1 --branch 3.0.3 https://github.com/libjpeg-turbo/libjpeg-turbo ljt
mkdir ljt/build
( cd ljt/build && cmake .. -DENABLE_SHARED=0 -DWITH_SIMD=0 -DWITH_TURBOJPEG=0 \
    -DCMAKE_BUILD_TYPE=Release > /dev/null && make -j4 jpeg-static > /dev/null )
git clone -q --depth 1 https://github.com/ilyakurdyukov/jpeg-quantsmooth jqs
( cd jqs && make SIMD=none JPEGLIB="-I$W/ljt -I$W/ljt/build $W/ljt/build/libjpeg.a" > /dev/null \
    && cp jpegqs "$OUT/jpegqs" )

rm -rf "$W"
echo "built: $OUT/knusperli $OUT/jpegqs"
