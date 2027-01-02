# Product photos in Qt Quick

On Ubuntu 22.04 use Qt 5.15 with Qt Quick 2 and the JPEG plugin, CMake,
a C++17 compiler and OpenSSL development headers. Run from the repository root.

```sh
nice -n 15 cmake -S tests/images/qt -B build/listing-image
nice -n 15 cmake --build build/listing-image -j1
nice -n 15 ctest --test-dir build/listing-image --output-on-failure
```

The product photo test checks file preparation and storage, including two different
photos selected from the same path. The listing test loads the QML delegate and provider
offscreen. A fake ValueLoader delivers replies on worker threads. No wallet,
network, daemon or GPU is needed. The test checks byte and dimension limits,
a wrong digest, invalid formats and data, a retry after a miss, two viewers
waiting on one request, PNG and JPEG display, local thumbnail fallback and
compatibility with local BMP avatars.

As a negative control, remove the digest check in the provider's receive path.
The valid PNG returned under an incorrect digest must then fail the test.
