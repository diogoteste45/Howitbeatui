# Native library inventory

Static inspection of the eight supplied binaries using `file`, `readelf -h`, `readelf -d`, `stat` and `sha256sum`. All are ELF64 AArch64 shared objects, Android API 30, NDK r28c (13676358).

| Library | Bytes | Symbols | Direct non-system dependencies |
|---|---:|---|---|
| libdxvk_d3d11.so | 2195480 | not stripped | libdxvk_dxgi.so |
| libdxvk_dxgi.so | 9135728 | not stripped, debug info | none |
| libdxvk_v8d11.so | 2209064 | not stripped | libdxvk_v8gi.so |
| libdxvk_v8gi.so | 9139296 | not stripped, debug info | none |
| libfile_redirect_hook.so | 4216 | stripped | libhook_impl.so |
| libgsl_alloc_hook.so | 4512 | stripped | libhook_impl.so |
| libhook_impl.so | 272568 | stripped | none |
| libmain_hook.so | 4416 | stripped | libhook_impl.so |

Both DXGI variants list libvulkan.so and libandroid.so. Both D3D11 variants list libm.so. The four hook libraries list libandroid.so, liblog.so and libm.so. All eight list libc.so and libdl.so.

## SHA-256

```text
dc1e374498dc8f158fb26f9a9ad42022f73507d779dbdb696e622dc93d82ffec  libdxvk_d3d11.so
dca02ee95dad3baa552d40babd440ea6a95aca0948e1c1eed98879d05076ddfe  libdxvk_dxgi.so
e782e7d32e802d758a57dc74d1026ba3791153aa36a98d29838f8437776b0fd0  libdxvk_v8d11.so
7d5815d7bce13d547a9d8fe418ebd858c9cf91c8cf2186a5242e2a43a5d5aa01  libdxvk_v8gi.so
83e58244bf0203bd2ce2fc91d2926c2b02b425be0c79ce71ffa5db92de55b298  libfile_redirect_hook.so
9a3753cd91a4563a33b1928a1062445e94f6f814f2e1c70f44d1d079e7995751  libgsl_alloc_hook.so
874ed144e907632768c97e1e6f7d3256db34be7bc6c1c5f3a5702b374e8cc7d4  libhook_impl.so
cb6ca9a5ae5821ba9b007e23f5e587b3d79be786982c9e0f9aa18695963da0c7  libmain_hook.so
```

No binary was executed or modified. No C decompilation, rebuild or runtime validation has been performed. Binary identity in GitHub release assets has not been verified.
