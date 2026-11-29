/*
 * Copyright 2026, UNSW
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <microkit.h>

#include <libvmm/libvmm.h>
#include <libvmm/arch/aarch64/psci.h>
#include <sddf/network/config.h>
#include <sddf/network/constants.h>
#include <sddf/network/queue.h>
#include <sddf/serial/config.h>
#include <sddf/serial/queue.h>
#include <sddf/timer/client.h>
#include <sddf/timer/config.h>
#include <sddf/util/util.h>

#define GUEST_RAM_GPA       0x40000000
#define REFRESH_RAM_SIZE GUEST_RAM_SIZE
#define BOOT_WATCHDOG_NS UINT64_C(2000000000)

__attribute__((__section__(".serial_client_config"))) serial_client_config_t serial_config;
__attribute__((__section__(".net_client_config"))) net_client_config_t net_config;
__attribute__((__section__(".timer_client_config"))) timer_client_config_t timer_config;
__attribute__((__section__(".vmm_config"))) vmm_config_t vmm_config;

extern char _guest_kernel_image[];
extern char _guest_kernel_image_end[];
extern char _guest_dtb_image[];
extern char _guest_dtb_image_end[];
extern char _guest_initrd_image[];
extern char _guest_initrd_image_end[];

static serial_queue_handle_t serial_rx_queue;
static serial_queue_handle_t serial_tx_queue;
static net_queue_handle_t net_rx_queue;
static net_queue_handle_t net_tx_queue;

static struct virtio_console_device console;
static struct virtio_net_device network;

static size_t sample_count;
static uint64_t boot_started_at;
static guest_refresh_t refresh;
static uint64_t boot_samples[BOOT_COUNT];
static uint64_t sorted_samples[BOOT_COUNT];

static inline uint64_t read_cycle_counter(void)
{
    uint64_t value;

    __asm__ volatile("isb; mrs %0, pmccntr_el0" : "=r"(value) :: "memory");
    return value;
}

static void mark_guest_start(void *cookie)
{
    (void)cookie;

    /* RAM and device restoration has completed and the VCPU remains stopped. */
    boot_started_at = read_cycle_counter();
}

static uint64_t integer_square_root(uint64_t value)
{
    uint64_t result = 0;
    uint64_t bit = UINT64_C(1) << 62;

    while (bit > value) {
        bit >>= 2;
    }

    while (bit != 0) {
        if (value >= result + bit) {
            value -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }

        bit >>= 2;
    }

    return result;
}

static void sort_samples(uint64_t samples[], size_t count)
{
    for (size_t i = 1; i < count; i++) {
        uint64_t sample = samples[i];
        size_t j = i;

        while (j > 0 && samples[j - 1] > sample) {
            samples[j] = samples[j - 1];
            j--;
        }

        samples[j] = sample;
    }
}

static void report_statistics(void)
{
    uint64_t sum = 0;

    memcpy(sorted_samples, boot_samples, sizeof(sorted_samples));
    sort_samples(sorted_samples, BOOT_COUNT);

    for (size_t i = 0; i < BOOT_COUNT; i++) {
        sum += boot_samples[i];
    }

    uint64_t mean = sum / BOOT_COUNT;
    uint64_t median;
    if ((BOOT_COUNT & 1) == 0) {
        median =
            (sorted_samples[BOOT_COUNT / 2 - 1] + sorted_samples[BOOT_COUNT / 2]) / 2;
    } else {
        median = sorted_samples[BOOT_COUNT / 2];
    }

    size_t p99_index = (99 * BOOT_COUNT + 99) / 100 - 1;
    uint64_t squared_error_sum = 0;
    for (size_t i = 0; i < BOOT_COUNT; i++) {
        uint64_t error = boot_samples[i] > mean ?
                             boot_samples[i] - mean :
                             mean - boot_samples[i];
        squared_error_sum += error * error;
    }

    uint64_t stddev = integer_square_root(squared_error_sum / BOOT_COUNT);

    LOG_VMM("UKF_BOOT_VM|STATS|samples=%u|mean=%lu|median=%lu|p99=%lu|stddev=%lu\n",
            BOOT_COUNT,
            mean,
            median,
            sorted_samples[p99_index],
            stddev);
}

#if BOOT_DIAGNOSTICS
static size_t watchdog_boot_count;

static void report_stalled_guest(void)
{
    seL4_UserContext regs = {0};
    seL4_Error err = seL4_TCB_ReadRegisters(BASE_VM_TCB_CAP + GUEST_BOOT_VCPU_ID,
                                             false,
                                             0,
                                             SEL4_USER_CONTEXT_SIZE,
                                             &regs);
    if (err != seL4_NoError) {
        LOG_VMM_ERR("failed to read stalled guest registers: %d\n", err);
        return;
    }

    LOG_VMM_ERR("guest boot watchdog expired: pc=0x%lx sp=0x%lx x0=0x%lx spsr=0x%lx\n",
                regs.pc,
                regs.sp,
                regs.x0,
                regs.spsr);

    seL4_Word esr = microkit_vcpu_arm_read_reg(GUEST_BOOT_VCPU_ID, seL4_VCPUReg_ESR);
    seL4_Word far = microkit_vcpu_arm_read_reg(GUEST_BOOT_VCPU_ID, seL4_VCPUReg_FAR);
    seL4_Word elr = microkit_vcpu_arm_read_reg(GUEST_BOOT_VCPU_ID, seL4_VCPUReg_ELR_EL1);
    seL4_Word sp_el1 = microkit_vcpu_arm_read_reg(GUEST_BOOT_VCPU_ID, seL4_VCPUReg_SP_EL1);

    LOG_VMM_ERR("guest exception state: esr=0x%lx far=0x%lx elr=0x%lx sp_el1=0x%lx\n",
                esr,
                far,
                elr,
                sp_el1);
    vcpu_print_regs(GUEST_BOOT_VCPU_ID);
    LOG_VMM("UKF_BOOT_DIAG|END\n");
}

static void arm_boot_watchdog(void)
{
    watchdog_boot_count = sample_count;
    sddf_timer_set_timeout(timer_config.driver_id, BOOT_WATCHDOG_NS);
}
#else
static void arm_boot_watchdog(void)
{
}
#endif

#if defined(BOARD_qemu_virt_aarch64)
static void sync_emulated_ram(uintptr_t start, uintptr_t end)
{
    (void)start;
    (void)end;

    /* QEMU TCG has no guest cache model. Emulating a cache operation for
     * every restored line adds minutes without changing memory visibility. */
    __asm__ volatile("" ::: "memory");
}
#endif

static int find_virtio_device(uint32_t type)
{
    for (size_t i = 0; i < vmm_config.num_virtio_mmio_devices; i++) {
        if (vmm_config.virtio_mmio_devices[i].type == type) {
            return (int)i;
        }
    }

    return -1;
}

static bool reset_devices(void *cookie)
{
    (void)cookie;

    return virtio_device_reset(&console.virtio_device) &&
           virtio_device_reset(&network.virtio_device);
}

static bool guest_system_off(size_t vcpu_id)
{
    (void)vcpu_id;

    boot_samples[sample_count] = read_cycle_counter() - boot_started_at;
    LOG_VMM("UKF_BOOT_VM|sample=%zu|cycles=%lu\n",
            sample_count + 1,
            boot_samples[sample_count]);

    sample_count++;
    if (sample_count == BOOT_COUNT) {
        report_statistics();
        LOG_VMM("guest completed %zu boots\n", sample_count);
        LOG_VMM("UKF_BOOT_VM|PASS\n");

        guest_stop();
        return true;
    }

    bool success = guest_refresh_quiesced(&refresh);
    if (success) {
        arm_boot_watchdog();
    }

    return success;
}

static bool initialise_guest(void)
{
    arch_guest_init_t config = {
        .num_vcpus = 1,
        .num_guest_ram_regions = 1,
        .guest_ram_regions = {
            {
                .gpa_start = GUEST_RAM_GPA,
                .size = vmm_config.ram_size,
                .vmm_vaddr = (void *)vmm_config.ram,
            },
        },
    };

    return guest_init(config);
}

static bool initialise_devices(void)
{
    int console_index = find_virtio_device(VIRTIO_DEVICE_ID_CONSOLE);
    int network_index = find_virtio_device(VIRTIO_DEVICE_ID_NET);

    if (console_index < 0 || network_index < 0) {
        LOG_VMM_ERR("guest VirtIO devices are missing\n");
        return false;
    }

    vmm_config_virtio_mmio_device_t *console_config =
        &vmm_config.virtio_mmio_devices[console_index];

    bool success = virtio_mmio_console_init(
        &console,
        console_config->base,
        console_config->size,
        ARM_GIC_IRQ_ROUTE(GUEST_BOOT_VCPU_ID, console_config->irq),
        &serial_rx_queue,
        &serial_tx_queue,
        serial_config.tx.id,
        serial_config.rx.id
    );
    if (!success) {
        return false;
    }

    net_queue_init(&net_rx_queue,
                   net_config.rx.free_queue.vaddr,
                   net_config.rx.active_queue.vaddr,
                   net_config.rx.num_buffers);
    net_queue_init(&net_tx_queue,
                   net_config.tx.free_queue.vaddr,
                   net_config.tx.active_queue.vaddr,
                   net_config.tx.num_buffers);
    net_buffers_init(&net_tx_queue, 0);

    vmm_config_virtio_mmio_device_t *network_config =
        &vmm_config.virtio_mmio_devices[network_index];

    return virtio_mmio_net_init(
        &network,
        network_config->base,
        network_config->size,
        ARM_GIC_IRQ_ROUTE(GUEST_BOOT_VCPU_ID, network_config->irq),
        &net_rx_queue,
        &net_tx_queue,
        (uintptr_t)net_config.rx_data.vaddr,
        (uintptr_t)net_config.tx_data.vaddr,
        net_config.rx.id,
        net_config.tx.id,
        net_config.mac_addr.addr,
        false);
}

static bool prepare_snapshot(void)
{
    size_t kernel_size = _guest_kernel_image_end - _guest_kernel_image;
    size_t dtb_size = _guest_dtb_image_end - _guest_dtb_image;
    size_t initrd_size = _guest_initrd_image_end - _guest_initrd_image;
    uintptr_t entry = linux_setup_images(
        GUEST_RAM_GPA,
        (uintptr_t)_guest_kernel_image,
        kernel_size,
        (uintptr_t)_guest_dtb_image,
        vmm_config.dtb,
        dtb_size,
        (uintptr_t)_guest_initrd_image,
        vmm_config.initrd,
        initrd_size);
    if (entry == 0) {
        return false;
    }

    memcpy((void *)GUEST_SNAPSHOT_VADDR,
           (const void *)vmm_config.ram,
           vmm_config.ram_size);

    refresh = (guest_refresh_t) {
        .ram_vaddr = vmm_config.ram,
        .ram_snapshot = (const void *)GUEST_SNAPSHOT_VADDR,
        .ram_size = REFRESH_RAM_SIZE,
        .entry = entry,
        .boot_arg = vmm_config.dtb,
#if defined(BOARD_qemu_virt_aarch64)
        .sync_ram = sync_emulated_ram,
#endif
        .reset_devices = reset_devices,
        .before_start = mark_guest_start,
    };

    return true;
}

void init(void)
{
    if (!serial_config_check_magic(&serial_config) ||
        !net_config_check_magic(&net_config) ||
        !timer_config_check_magic(&timer_config) ||
        !vmm_config_check_magic(&vmm_config)) {
        LOG_VMM_ERR("invalid generated configuration\n");
        return;
    }

    if (vmm_config.ram_size != GUEST_RAM_SIZE) {
        LOG_VMM_ERR("guest RAM and snapshot sizes differ\n");
        return;
    }

    serial_queue_init(&serial_rx_queue,
                      serial_config.rx.queue.vaddr,
                      serial_config.rx.data.size,
                      serial_config.rx.data.vaddr);
    serial_queue_init(&serial_tx_queue,
                      serial_config.tx.queue.vaddr,
                      serial_config.tx.data.size,
                      serial_config.tx.data.vaddr);

    serial_putchar_init(serial_config.tx.id, &serial_tx_queue);

    if (!initialise_guest() || !initialise_devices() ||
        !prepare_snapshot()) {
        LOG_VMM_ERR("failed to prepare Unikraft guest\n");
        return;
    }

    if (!psci_register_system_off_handler(guest_system_off)) {
        LOG_VMM_ERR("failed to register PSCI system-off handler\n");
        return;
    }

    mark_guest_start(NULL);
    if (!guest_start(refresh.entry, refresh.boot_arg, 0)) {
        LOG_VMM_ERR("failed to start Unikraft guest\n");
        return;
    }

    arm_boot_watchdog();
}

void notified(microkit_channel ch)
{
    if (ch == serial_config.rx.id) {
        (void)virtio_console_queue_notify(&console);
    } else if (ch == net_config.rx.id) {
        virtio_net_handle_rx(&network);
#if BOOT_DIAGNOSTICS
    } else if (ch == timer_config.driver_id) {
        if (sample_count == watchdog_boot_count) {
            report_stalled_guest();
        }
#endif
    } else if (ch != serial_config.tx.id && ch != net_config.tx.id) {
        LOG_VMM_ERR("unexpected channel %u\n", ch);
    }
}

seL4_Bool fault(microkit_child child,
                microkit_msginfo msginfo,
                microkit_msginfo *reply_msginfo)
{
    if (!fault_handle(child, msginfo)) {
        return seL4_False;
    }

    *reply_msginfo = microkit_msginfo_new(0, 0);
    return seL4_True;
}
