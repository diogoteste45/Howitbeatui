.text
.p2align 2
.global renut_create_device_checked
.type renut_create_device_checked,%function
renut_create_device_checked:
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    str x21, [sp, #32]
    mov x19, x3
    mov x20, x1
    // Require the BDA feature actually enabled by the existing Plume constructor.
    ldr x8, [x20, #8]
    mov w10, #0xb5e8
    movk w10, #0x3b9e, lsl #16
1:  cbz x8, missing_feature
    ldr w11, [x8]
    cmp w11, w10
    b.eq 2f
    ldr x8, [x8, #8]
    b 1b
2:  ldr w11, [x8, #16]
    cbz w11, missing_feature
    blr x9
    cbnz w0, done
    ldr x21, [x19]
    cbz x21, missing_feature
    // Resolve on the actual logical device, not a different Vulkan loader.
    adrp x20, gdpa_slot
    ldr x8, [x20, :lo12:gdpa_slot]
    cbz x8, missing_dispatch
    mov x0, x21
    adr x1, core_name
    blr x8
    cbnz x0, have_address
    ldr x8, [x20, :lo12:gdpa_slot]
    mov x0, x21
    adr x1, khr_name
    blr x8
    cbz x0, missing_dispatch
have_address:
    adrp x8, bda_slot
    str x0, [x8, :lo12:bda_slot]
    mov x3, x0
    adrp x8, custom_handle
    ldr x4, [x8, :lo12:custom_handle]
    mov w0, #4
    adr x1, log_tag
    adr x2, ok_msg
    bl log_print
    mov w0, #0
    b done
missing_dispatch:
    adrp x8, destroy_slot
    ldr x8, [x8, :lo12:destroy_slot]
    cbz x8, missing_feature
    mov x0, x21
    mov x1, xzr
    blr x8
missing_feature:
    str xzr, [x19]
    mov w0, #6
    adr x1, log_tag
    adr x2, fail_msg
    bl log_print
    mov w0, #-8
done:
    ldr x21, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret
.size renut_create_device_checked, .-renut_create_device_checked
core_name: .asciz "vkGetBufferDeviceAddress"
khr_name: .asciz "vkGetBufferDeviceAddressKHR"
log_tag: .asciz "FIFA10-RENUT"
ok_msg: .asciz "BDA resolved on VkDevice: %p; custom driver handle=%p"
fail_msg: .asciz "ReNUT requires enabled bufferDeviceAddress and real Vulkan device dispatch; initialization rejected"
