#include <furi_hal_serial.h>
#include "furi_hal_serial_types_i.h"

#include <stdbool.h>
#include <stm32wbxx_ll_lpuart.h>
#include <stm32wbxx_ll_usart.h>
#include <stm32wbxx_ll_rcc.h>
#include <stm32wbxx_ll_dma.h>
#include <furi_hal_resources.h>
#include <furi_hal_interrupt.h>
#include <furi_hal_bus.h>

#include <furi.h>

#define FURI_HAL_SERIAL_USART_OVERSAMPLING LL_USART_OVERSAMPLING_16

typedef struct {
    uint8_t* buffer_rx_ptr;
    size_t buffer_rx_index_write;
    size_t buffer_rx_index_read;
    bool enabled;
    FuriHalSerialHandle* handle;
    FuriHalSerialAsyncRxCallback rx_byte_callback;
    FuriHalSerialDmaRxCallback rx_dma_callback;
    void* context;
    FuriSemaphore* tx_dma_sem;
    volatile bool tx_dma_active;
    volatile bool tx_tc_waiting;
    bool tx_dma_unsupported;
} FuriHalSerial;

typedef void (*FuriHalSerialControlFunc)(USART_TypeDef*);

typedef struct {
    USART_TypeDef* periph;
    GpioAltFn alt_fn;
    const GpioPin* gpio[FuriHalSerialDirectionMax];
    FuriHalSerialControlFunc enable[FuriHalSerialDirectionMax];
    FuriHalSerialControlFunc disable[FuriHalSerialDirectionMax];
} FuriHalSerialConfig;

static const FuriHalSerialConfig furi_hal_serial_config[FuriHalSerialIdMax] = {
    [FuriHalSerialIdUsart] =
        {
            .periph = USART1,
            .alt_fn = GpioAltFn7USART1,
            .gpio =
                {
                    [FuriHalSerialDirectionTx] = &gpio_usart_tx,
                    [FuriHalSerialDirectionRx] = &gpio_usart_rx,
                },
            .enable =
                {
                    [FuriHalSerialDirectionTx] = LL_USART_EnableDirectionTx,
                    [FuriHalSerialDirectionRx] = LL_USART_EnableDirectionRx,
                },
            .disable =
                {
                    [FuriHalSerialDirectionTx] = LL_USART_DisableDirectionTx,
                    [FuriHalSerialDirectionRx] = LL_USART_DisableDirectionRx,
                },
        },
    [FuriHalSerialIdLpuart] =
        {
            .periph = LPUART1,
            .alt_fn = GpioAltFn8LPUART1,
            .gpio =
                {
                    [FuriHalSerialDirectionTx] = &gpio_ext_pc1,
                    [FuriHalSerialDirectionRx] = &gpio_ext_pc0,
                },
            .enable =
                {
                    [FuriHalSerialDirectionTx] = LL_LPUART_EnableDirectionTx,
                    [FuriHalSerialDirectionRx] = LL_LPUART_EnableDirectionRx,
                },
            .disable =
                {
                    [FuriHalSerialDirectionTx] = LL_LPUART_DisableDirectionTx,
                    [FuriHalSerialDirectionRx] = LL_LPUART_DisableDirectionRx,
                },
        },
};

static_assert(DMA_IFCR_CTCIF4 == DMA_ISR_TCIF4);
static_assert(DMA_IFCR_CTEIF4 == DMA_ISR_TEIF4);
static_assert(DMA_IFCR_CTCIF5 == DMA_ISR_TCIF5);
static_assert(DMA_IFCR_CTEIF5 == DMA_ISR_TEIF5);
static_assert(DMA_IFCR_CHTIF6 == DMA_ISR_HTIF6);
static_assert(DMA_IFCR_CTCIF6 == DMA_ISR_TCIF6);
static_assert(DMA_IFCR_CTEIF6 == DMA_ISR_TEIF6);
static_assert(DMA_IFCR_CHTIF7 == DMA_ISR_HTIF7);
static_assert(DMA_IFCR_CTCIF7 == DMA_ISR_TCIF7);
static_assert(DMA_IFCR_CTEIF7 == DMA_ISR_TEIF7);
static_assert(LL_USART_PRESCALER_DIV1 == 0);
static_assert(LL_USART_PRESCALER_DIV256 == 11);
static_assert(LL_LPUART_PRESCALER_DIV1 == LL_USART_PRESCALER_DIV1);
static_assert(LL_LPUART_PRESCALER_DIV256 == LL_USART_PRESCALER_DIV256);

typedef struct {
    DMA_Channel_TypeDef* tx_ch;
    DMAMUX_Channel_TypeDef* tx_dmamux;
    DMA_Channel_TypeDef* rx_ch;
    DMAMUX_Channel_TypeDef* rx_dmamux;
    uint32_t tx_flags;
    uint32_t rx_ht_flag;
    uint32_t rx_tc_flag;
    uint32_t rx_te_flag;
    uint8_t tx_dmamux_req;
    uint8_t rx_dmamux_req;
    uint8_t tx_dma_irq;
    uint8_t rx_dma_irq;
    uint8_t uart_irq;
    uint8_t bus;
} FuriHalSerialDmaConfig;

static const FuriHalSerialDmaConfig furi_hal_serial_dma_cfg[FuriHalSerialIdMax] = {
    [FuriHalSerialIdUsart] =
        {
            .tx_ch = DMA1_Channel4,
            .tx_dmamux = DMAMUX1_Channel3,
            .rx_ch = DMA1_Channel6,
            .rx_dmamux = DMAMUX1_Channel5,
            .tx_flags = DMA_ISR_TCIF4 | DMA_ISR_TEIF4,
            .rx_ht_flag = DMA_ISR_HTIF6,
            .rx_tc_flag = DMA_ISR_TCIF6,
            .rx_te_flag = DMA_ISR_TEIF6,
            .tx_dmamux_req = LL_DMAMUX_REQ_USART1_TX,
            .rx_dmamux_req = LL_DMAMUX_REQ_USART1_RX,
            .tx_dma_irq = FuriHalInterruptIdDma1Ch4,
            .rx_dma_irq = FuriHalInterruptIdDma1Ch6,
            .uart_irq = FuriHalInterruptIdUart1,
            .bus = FuriHalBusUSART1,
        },
    [FuriHalSerialIdLpuart] =
        {
            .tx_ch = DMA1_Channel5,
            .tx_dmamux = DMAMUX1_Channel4,
            .rx_ch = DMA1_Channel7,
            .rx_dmamux = DMAMUX1_Channel6,
            .tx_flags = DMA_ISR_TCIF5 | DMA_ISR_TEIF5,
            .rx_ht_flag = DMA_ISR_HTIF7,
            .rx_tc_flag = DMA_ISR_TCIF7,
            .rx_te_flag = DMA_ISR_TEIF7,
            .tx_dmamux_req = LL_DMAMUX_REQ_LPUART1_TX,
            .rx_dmamux_req = LL_DMAMUX_REQ_LPUART1_RX,
            .tx_dma_irq = FuriHalInterruptIdDma1Ch5,
            .rx_dma_irq = FuriHalInterruptIdDma1Ch7,
            .uart_irq = FuriHalInterruptIdLpUart1,
            .bus = FuriHalBusLPUART1,
        },
};

static FuriHalSerial furi_hal_serial[FuriHalSerialIdMax] = {0};

static size_t furi_hal_serial_dma_bytes_available(FuriHalSerialId ch);

static void furi_hal_serial_async_rx_configure(
    FuriHalSerialHandle* handle,
    FuriHalSerialAsyncRxCallback callback,
    void* context);

static void furi_hal_serial_irq_callback(void* context) {
    const FuriHalSerialId id = (FuriHalSerialId)(uintptr_t)context;
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    FuriHalSerial* serial = &furi_hal_serial[id];

    if(LL_USART_IsEnabledIT_TC(periph) && LL_USART_IsActiveFlag_TC(periph)) {
        LL_USART_DisableIT_TC(periph);
        LL_USART_ClearFlag_TC(periph);
        if(serial->tx_tc_waiting) {
            serial->tx_tc_waiting = false;
            furi_semaphore_release(serial->tx_dma_sem);
        }
    }

    FuriHalSerialRxEvent event = 0;
    const uint32_t isr = periph->ISR;
    // Notification flags
    if(isr & USART_ISR_RXNE_RXFNE) {
        event |= FuriHalSerialRxEventData;
    }
    if(isr & USART_ISR_IDLE) {
        periph->ICR = USART_ICR_IDLECF;
        event |= FuriHalSerialRxEventIdle;
    }
    // Error flags
    if(isr & USART_ISR_ORE) {
        periph->ICR = USART_ICR_ORECF;
        event |= FuriHalSerialRxEventOverrunError;
    }
    if(isr & USART_ISR_NE) {
        periph->ICR = USART_ICR_NECF;
        event |= FuriHalSerialRxEventNoiseError;
    }
    if(isr & USART_ISR_FE) {
        periph->ICR = USART_ICR_FECF;
        event |= FuriHalSerialRxEventFrameError;
    }
    if(isr & USART_ISR_PE) {
        periph->ICR = USART_ICR_PECF;
        event |= FuriHalSerialRxEventParityError;
    }

    if(event) {
        if(serial->buffer_rx_ptr == NULL) {
            if(serial->rx_byte_callback) {
                serial->rx_byte_callback(serial->handle, event, serial->context);
            }
        } else {
            if(serial->rx_dma_callback) {
                serial->rx_dma_callback(
                    serial->handle,
                    event,
                    furi_hal_serial_dma_bytes_available(id),
                    serial->context);
            }
        }
    }
}

static void furi_hal_serial_dma_tx_isr(void* context) {
    const FuriHalSerialId id = (FuriHalSerialId)(uintptr_t)context;
    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
    if(DMA1->ISR & cfg->tx_flags) {
        DMA1->IFCR = cfg->tx_flags;
        cfg->tx_ch->CCR = 0;
        LL_USART_DisableDMAReq_TX(furi_hal_serial_config[id].periph);
        furi_semaphore_release(furi_hal_serial[id].tx_dma_sem);
    }
}

static void furi_hal_serial_dma_rx_isr(void* context) {
    const FuriHalSerialId id = (FuriHalSerialId)(uintptr_t)context;
    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
    FuriHalSerial* serial = &furi_hal_serial[id];
    const uint32_t isr = DMA1->ISR;
    if(isr & cfg->rx_ht_flag) {
        DMA1->IFCR = cfg->rx_ht_flag;
        serial->buffer_rx_index_write = FURI_HAL_SERIAL_DMA_BUFFER_SIZE - cfg->rx_ch->CNDTR;
        if((serial->buffer_rx_index_read > serial->buffer_rx_index_write) ||
           (serial->buffer_rx_index_read < FURI_HAL_SERIAL_DMA_BUFFER_SIZE / 4)) {
            if(serial->rx_dma_callback) {
                serial->rx_dma_callback(
                    serial->handle,
                    FuriHalSerialRxEventData,
                    furi_hal_serial_dma_bytes_available(id),
                    serial->context);
            }
        }
    } else if(isr & cfg->rx_tc_flag) {
        DMA1->IFCR = cfg->rx_tc_flag;
        if(serial->buffer_rx_index_read < FURI_HAL_SERIAL_DMA_BUFFER_SIZE * 3 / 4) {
            if(serial->rx_dma_callback) {
                serial->rx_dma_callback(
                    serial->handle,
                    FuriHalSerialRxEventData,
                    furi_hal_serial_dma_bytes_available(id),
                    serial->context);
            }
        }
    }
}

static void furi_hal_serial_init_dma_rx(FuriHalSerialId id) {
    FuriHalSerial* serial = &furi_hal_serial[id];
    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    DMA_Channel_TypeDef* ch = cfg->rx_ch;

    furi_check(serial->buffer_rx_ptr == NULL);
    serial->buffer_rx_index_write = 0;
    serial->buffer_rx_index_read = 0;
    serial->buffer_rx_ptr = malloc(FURI_HAL_SERIAL_DMA_BUFFER_SIZE);

    ch->CCR = 0;
    ch->CMAR = (uint32_t)serial->buffer_rx_ptr;
    ch->CPAR = (uint32_t)&periph->RDR;
    ch->CNDTR = FURI_HAL_SERIAL_DMA_BUFFER_SIZE;
    MODIFY_REG(cfg->rx_dmamux->CCR, DMAMUX_CxCR_DMAREQ_ID, cfg->rx_dmamux_req);

    furi_hal_interrupt_set_isr(cfg->rx_dma_irq, furi_hal_serial_dma_rx_isr, (void*)(uintptr_t)id);

    DMA1->IFCR = cfg->rx_ht_flag | cfg->rx_tc_flag | cfg->rx_te_flag;

    ch->CCR = LL_DMA_DIRECTION_PERIPH_TO_MEMORY | LL_DMA_MODE_CIRCULAR |
              LL_DMA_PERIPH_NOINCREMENT | LL_DMA_MEMORY_INCREMENT | LL_DMA_PDATAALIGN_BYTE |
              LL_DMA_MDATAALIGN_BYTE | LL_DMA_PRIORITY_HIGH | DMA_CCR_TCIE | DMA_CCR_HTIE |
              DMA_CCR_EN;
    LL_USART_EnableDMAReq_RX(periph);
    LL_USART_EnableIT_IDLE(periph);
}

static void furi_hal_serial_deinit_dma_rx(FuriHalSerialId id) {
    FuriHalSerial* serial = &furi_hal_serial[id];
    if(serial->buffer_rx_ptr != NULL) {
        const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
        USART_TypeDef* periph = furi_hal_serial_config[id].periph;
        cfg->rx_ch->CCR = 0;
        LL_USART_DisableDMAReq_RX(periph);
        LL_USART_DisableIT_IDLE(periph);
        DMA1->IFCR = cfg->rx_tc_flag | cfg->rx_ht_flag | cfg->rx_te_flag;
        furi_hal_interrupt_set_isr(cfg->rx_dma_irq, NULL, NULL);
        free(serial->buffer_rx_ptr);
        serial->buffer_rx_ptr = NULL;
    }
}

static void furi_hal_serial_usart_init(FuriHalSerialHandle* handle, uint32_t baud) {
    furi_hal_bus_enable(FuriHalBusUSART1);
    LL_RCC_SetUSARTClockSource(LL_RCC_USART1_CLKSOURCE_PCLK2);

    furi_hal_gpio_init_ex(
        &gpio_usart_tx,
        GpioModeAltFunctionPushPull,
        GpioPullUp,
        GpioSpeedVeryHigh,
        GpioAltFn7USART1);
    furi_hal_gpio_init_ex(
        &gpio_usart_rx,
        GpioModeAltFunctionPushPull,
        GpioPullUp,
        GpioSpeedVeryHigh,
        GpioAltFn7USART1);

    LL_USART_InitTypeDef USART_InitStruct;
    USART_InitStruct.PrescalerValue = LL_USART_PRESCALER_DIV1;
    USART_InitStruct.BaudRate = baud;
    USART_InitStruct.DataWidth = LL_USART_DATAWIDTH_8B;
    USART_InitStruct.StopBits = LL_USART_STOPBITS_1;
    USART_InitStruct.Parity = LL_USART_PARITY_NONE;
    USART_InitStruct.TransferDirection = LL_USART_DIRECTION_TX_RX;
    USART_InitStruct.HardwareFlowControl = LL_USART_HWCONTROL_NONE;
    USART_InitStruct.OverSampling = FURI_HAL_SERIAL_USART_OVERSAMPLING;
    LL_USART_Init(USART1, &USART_InitStruct);
    LL_USART_EnableFIFO(USART1);
    LL_USART_ConfigAsyncMode(USART1);

    LL_USART_Enable(USART1);

    while(!LL_USART_IsActiveFlag_TEACK(USART1) || !LL_USART_IsActiveFlag_REACK(USART1))
        ;

    furi_hal_serial_set_br(handle, baud);
    LL_USART_DisableIT_ERROR(USART1);
    furi_hal_serial[handle->id].enabled = true;
}

static void furi_hal_serial_dma_tx_wait_idle(FuriHalSerialId id) {
    while(furi_hal_serial[id].tx_dma_active) {
        if(furi_kernel_is_running() && !FURI_IS_IRQ_MODE()) {
            furi_delay_tick(1);
        }
    }
}

static void furi_hal_serial_wait_tc_it(FuriHalSerialId id) {
    FuriHalSerial* serial = &furi_hal_serial[id];
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    if(LL_USART_IsActiveFlag_TC(periph)) return;

    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
    const bool has_rx_isr = (serial->rx_byte_callback != NULL) ||
                            (serial->rx_dma_callback != NULL);
    if(!has_rx_isr) {
        furi_hal_interrupt_set_isr(
            cfg->uart_irq, furi_hal_serial_irq_callback, (void*)(uintptr_t)id);
    }
    serial->tx_tc_waiting = true;
    LL_USART_EnableIT_TC(periph);
    furi_check(furi_semaphore_acquire(serial->tx_dma_sem, FuriWaitForever) == FuriStatusOk);
    if(!has_rx_isr) {
        furi_hal_interrupt_set_isr(cfg->uart_irq, NULL, NULL);
    }
}

static void furi_hal_serial_deinit_dma_tx(FuriHalSerialId id) {
    FuriHalSerial* serial = &furi_hal_serial[id];
    if(serial->tx_dma_sem != NULL) {
        const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
        USART_TypeDef* periph = furi_hal_serial_config[id].periph;
        LL_USART_DisableIT_TC(periph);
        LL_USART_DisableDMAReq_TX(periph);
        cfg->tx_ch->CCR = 0;
        DMA1->IFCR = cfg->tx_flags;
        furi_hal_interrupt_set_isr(cfg->tx_dma_irq, NULL, NULL);
        furi_semaphore_free(serial->tx_dma_sem);
        serial->tx_dma_sem = NULL;
    }
    serial->tx_tc_waiting = false;
    serial->tx_dma_active = false;
}

static void furi_hal_serial_lpuart_init(FuriHalSerialHandle* handle, uint32_t baud) {
    furi_hal_bus_enable(FuriHalBusLPUART1);
    LL_RCC_SetLPUARTClockSource(LL_RCC_LPUART1_CLKSOURCE_PCLK1);

    furi_hal_gpio_init_ex(
        &gpio_ext_pc0,
        GpioModeAltFunctionPushPull,
        GpioPullUp,
        GpioSpeedVeryHigh,
        GpioAltFn8LPUART1);
    furi_hal_gpio_init_ex(
        &gpio_ext_pc1,
        GpioModeAltFunctionPushPull,
        GpioPullUp,
        GpioSpeedVeryHigh,
        GpioAltFn8LPUART1);

    LL_LPUART_InitTypeDef LPUART_InitStruct;
    LPUART_InitStruct.PrescalerValue = LL_LPUART_PRESCALER_DIV1;
    LPUART_InitStruct.BaudRate = baud;
    LPUART_InitStruct.DataWidth = LL_LPUART_DATAWIDTH_8B;
    LPUART_InitStruct.StopBits = LL_LPUART_STOPBITS_1;
    LPUART_InitStruct.Parity = LL_LPUART_PARITY_NONE;
    LPUART_InitStruct.TransferDirection = LL_LPUART_DIRECTION_TX_RX;
    LPUART_InitStruct.HardwareFlowControl = LL_LPUART_HWCONTROL_NONE;
    LL_LPUART_Init(LPUART1, &LPUART_InitStruct);
    LL_LPUART_EnableFIFO(LPUART1);

    LL_LPUART_Enable(LPUART1);

    while(!LL_LPUART_IsActiveFlag_TEACK(LPUART1) || !LL_LPUART_IsActiveFlag_REACK(LPUART1))
        ;

    furi_hal_serial_set_br(handle, baud);
    LL_LPUART_DisableIT_ERROR(LPUART1);
    furi_hal_serial[handle->id].enabled = true;
}

void furi_hal_serial_init(FuriHalSerialHandle* handle, uint32_t baud) {
    furi_check(handle);
    if(handle->id == FuriHalSerialIdLpuart) {
        furi_hal_serial_lpuart_init(handle, baud);
    } else if(handle->id == FuriHalSerialIdUsart) {
        furi_hal_serial_usart_init(handle, baud);
    }
}

bool furi_hal_serial_is_baud_rate_supported(FuriHalSerialHandle* handle, uint32_t baud) {
    furi_check(handle);
    return baud >= 9600UL && baud <= 4000000UL;
}

static uint32_t furi_hal_serial_get_prescaler(FuriHalSerialHandle* handle, uint32_t baud) {
    uint32_t uartclk = LL_RCC_GetUSARTClockFreq(LL_RCC_USART1_CLKSOURCE);
    uint32_t divisor = (uartclk / baud);
    if(handle->id == FuriHalSerialIdUsart) {
        if(FURI_HAL_SERIAL_USART_OVERSAMPLING == LL_USART_OVERSAMPLING_16) {
            divisor = (divisor / 16) >> 12;
        } else {
            divisor = (divisor / 8) >> 12;
        }
    } else {
        divisor >>= 12;
    }

    static const uint8_t thresholds[] = {1, 2, 4, 6, 8, 10, 12, 16, 32, 64, 128};
    uint32_t prescaler = 0;
    while(prescaler < COUNT_OF(thresholds) && divisor >= thresholds[prescaler]) {
        prescaler++;
    }
    return prescaler;
}

void furi_hal_serial_set_br(FuriHalSerialHandle* handle, uint32_t baud) {
    furi_check(handle);
    const FuriHalSerialId id = handle->id;
    furi_hal_serial_dma_tx_wait_idle(id);
    uint32_t prescaler = furi_hal_serial_get_prescaler(handle, baud);
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    if(!LL_USART_IsEnabled(periph)) return;

    // Wait for transfer complete flag
    if((furi_hal_serial[id].tx_dma_sem != NULL) && !furi_hal_serial[id].tx_dma_unsupported &&
       furi_kernel_is_running() && !FURI_IS_IRQ_MODE()) {
        furi_hal_serial_wait_tc_it(id);
    } else {
        while(!LL_USART_IsActiveFlag_TC(periph))
            ;
    }

    LL_USART_Disable(periph);
    if(id == FuriHalSerialIdUsart) {
        uint32_t uartclk = LL_RCC_GetUSARTClockFreq(LL_RCC_USART1_CLKSOURCE);
        LL_USART_SetPrescaler(USART1, prescaler);
        LL_USART_SetBaudRate(USART1, uartclk, prescaler, FURI_HAL_SERIAL_USART_OVERSAMPLING, baud);
    } else {
        uint32_t uartclk = LL_RCC_GetLPUARTClockFreq(LL_RCC_LPUART1_CLKSOURCE);
        LL_LPUART_SetPrescaler(LPUART1, prescaler);
        LL_LPUART_SetBaudRate(LPUART1, uartclk, prescaler, baud);
    }
    LL_USART_Enable(periph);
}

// Avoid duplicating look-up tables between USART and LPUART
static_assert(LL_LPUART_DATAWIDTH_7B == LL_USART_DATAWIDTH_7B);
static_assert(LL_LPUART_DATAWIDTH_8B == LL_USART_DATAWIDTH_8B);
static_assert(LL_LPUART_DATAWIDTH_9B == LL_USART_DATAWIDTH_9B);
static_assert(LL_LPUART_PARITY_NONE == LL_USART_PARITY_NONE);
static_assert(LL_LPUART_PARITY_EVEN == LL_USART_PARITY_EVEN);
static_assert(LL_LPUART_PARITY_ODD == LL_USART_PARITY_ODD);
static_assert(LL_LPUART_STOPBITS_1 == LL_USART_STOPBITS_1);
static_assert(LL_LPUART_STOPBITS_2 == LL_USART_STOPBITS_2);

static const uint32_t serial_data_bits_lut[] = {
    [FuriHalSerialDataBits7] = LL_USART_DATAWIDTH_7B,
    [FuriHalSerialDataBits8] = LL_USART_DATAWIDTH_8B,
    [FuriHalSerialDataBits9] = LL_USART_DATAWIDTH_9B,
};

static const uint32_t serial_parity_lut[] = {
    [FuriHalSerialParityNone] = LL_USART_PARITY_NONE,
    [FuriHalSerialParityEven] = LL_USART_PARITY_EVEN,
    [FuriHalSerialParityOdd] = LL_USART_PARITY_ODD,
};

static const uint32_t serial_stop_bits_lut[] = {
    [FuriHalSerialStopBits0_5] = LL_USART_STOPBITS_0_5,
    [FuriHalSerialStopBits1] = LL_USART_STOPBITS_1,
    [FuriHalSerialStopBits1_5] = LL_USART_STOPBITS_1_5,
    [FuriHalSerialStopBits2] = LL_USART_STOPBITS_2,
};

void furi_hal_serial_configure_framing(
    FuriHalSerialHandle* handle,
    FuriHalSerialDataBits data_bits,
    FuriHalSerialParity parity,
    FuriHalSerialStopBits stop_bits) {
    furi_check(handle);
    const FuriHalSerialId id = handle->id;
    furi_check(id < FuriHalSerialIdMax);

    // Unsupported combinations
    if(data_bits == FuriHalSerialDataBits9) furi_check(parity == FuriHalSerialParityNone);
    if(data_bits == FuriHalSerialDataBits6) furi_check(parity != FuriHalSerialParityNone);
    if(id == FuriHalSerialIdLpuart) {
        furi_check(stop_bits == FuriHalSerialStopBits1 || stop_bits == FuriHalSerialStopBits2);
    }

    // Extend data word to account for parity bit
    if(parity != FuriHalSerialParityNone) data_bits++;

    furi_hal_serial_dma_tx_wait_idle(id);

    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    if(LL_USART_IsEnabled(periph)) {
        // Wait for transfer complete flag
        while(!LL_USART_IsActiveFlag_TC(periph))
            ;
        LL_USART_Disable(periph);
        LL_USART_SetDataWidth(periph, serial_data_bits_lut[data_bits]);
        LL_USART_SetParity(periph, serial_parity_lut[parity]);
        LL_USART_SetStopBitsLength(periph, serial_stop_bits_lut[stop_bits]);
        LL_USART_Enable(periph);
    }
}

void furi_hal_serial_deinit(FuriHalSerialHandle* handle) {
    furi_check(handle);
    const FuriHalSerialId id = handle->id;
    furi_check(id < FuriHalSerialIdMax);
    furi_hal_serial_dma_tx_wait_idle(id);
    furi_hal_serial_async_rx_configure(handle, NULL, NULL);
    furi_hal_serial_deinit_dma_tx(id);

    const FuriHalSerialDmaConfig* dma_cfg = &furi_hal_serial_dma_cfg[id];
    const FuriHalSerialConfig* cfg = &furi_hal_serial_config[id];
    if(furi_hal_bus_is_enabled(dma_cfg->bus)) {
        furi_hal_bus_disable(dma_cfg->bus);
    }
    if(LL_USART_IsEnabled(cfg->periph)) {
        LL_USART_Disable(cfg->periph);
    }
    furi_hal_serial_deinit_dma_rx(id);
    furi_hal_gpio_init(
        cfg->gpio[FuriHalSerialDirectionTx], GpioModeAnalog, GpioPullNo, GpioSpeedLow);
    furi_hal_gpio_init(
        cfg->gpio[FuriHalSerialDirectionRx], GpioModeAnalog, GpioPullNo, GpioSpeedLow);
    furi_hal_serial[id].enabled = false;
}

void furi_hal_serial_suspend(FuriHalSerialHandle* handle) {
    furi_check(handle);
    const FuriHalSerialId id = handle->id;
    furi_hal_serial_dma_tx_wait_idle(id);
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    if(LL_USART_IsEnabled(periph)) {
        LL_USART_Disable(periph);
    }
    furi_hal_serial[id].enabled = false;
}

void furi_hal_serial_resume(FuriHalSerialHandle* handle) {
    furi_check(handle);
    const FuriHalSerialId id = handle->id;
    if(!furi_hal_serial[id].enabled) {
        LL_USART_Enable(furi_hal_serial_config[id].periph);
        furi_hal_serial[id].enabled = true;
    }
}

void furi_hal_serial_tx(FuriHalSerialHandle* handle, const uint8_t* buffer, size_t buffer_size) {
    furi_check(handle);

    if(handle->id == FuriHalSerialIdUsart) {
        if(LL_USART_IsEnabled(USART1) == 0) return;

        while(buffer_size > 0) {
            while(!LL_USART_IsActiveFlag_TXE(USART1))
                ;

            LL_USART_TransmitData8(USART1, *buffer);
            buffer++;
            buffer_size--;
        }

    } else if(handle->id == FuriHalSerialIdLpuart) {
        if(LL_LPUART_IsEnabled(LPUART1) == 0) return;

        while(buffer_size > 0) {
            while(!LL_LPUART_IsActiveFlag_TXE(LPUART1))
                ;

            LL_LPUART_TransmitData8(LPUART1, *buffer);

            buffer++;
            buffer_size--;
        }
    }
}

void furi_hal_serial_tx_wait_complete(FuriHalSerialHandle* handle) {
    furi_check(handle);
    if(handle->id == FuriHalSerialIdUsart) {
        if(LL_USART_IsEnabled(USART1) == 0) return;

        while(!LL_USART_IsActiveFlag_TC(USART1))
            ;
    } else if(handle->id == FuriHalSerialIdLpuart) {
        if(LL_LPUART_IsEnabled(LPUART1) == 0) return;

        while(!LL_LPUART_IsActiveFlag_TC(LPUART1))
            ;
    }
}

void furi_hal_serial_dma_tx(
    FuriHalSerialHandle* handle,
    const uint8_t* buffer,
    size_t buffer_size,
    bool wait_complete) {
    furi_check(handle);
    if(buffer_size == 0) return;
    furi_check(buffer);

    const FuriHalSerialId id = handle->id;
    furi_check(id < FuriHalSerialIdMax);
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    if(!LL_USART_IsEnabled(periph)) return;

    FuriHalSerial* serial = &furi_hal_serial[id];

    // Fall back to polling TX if RTOS scheduler is not running, in IRQ context,
    // or if UART TX DMA requests are not serviced (e.g. emulator without DMAT).
    if(!furi_kernel_is_running() || FURI_IS_IRQ_MODE() || serial->tx_dma_unsupported) {
        furi_hal_serial_tx(handle, buffer, buffer_size);
        if(wait_complete) {
            furi_hal_serial_tx_wait_complete(handle);
        }
        return;
    }

    if(serial->tx_dma_sem == NULL) {
        serial->tx_dma_sem = furi_semaphore_alloc(1, 0);
    }

    // Drain any stale token before starting a new transfer
    while(furi_semaphore_acquire(serial->tx_dma_sem, 0) == FuriStatusOk) {
    }

    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];
    DMA_Channel_TypeDef* ch = cfg->tx_ch;
    serial->tx_dma_active = true;

    ch->CCR = 0;
    ch->CMAR = (uint32_t)buffer;
    ch->CPAR = (uint32_t)&periph->TDR;
    ch->CNDTR = buffer_size;
    MODIFY_REG(cfg->tx_dmamux->CCR, DMAMUX_CxCR_DMAREQ_ID, cfg->tx_dmamux_req);

    DMA1->IFCR = cfg->tx_flags;
    LL_USART_ClearFlag_TC(periph);

    furi_hal_interrupt_set_isr(cfg->tx_dma_irq, furi_hal_serial_dma_tx_isr, (void*)(uintptr_t)id);

    LL_USART_EnableDMAReq_TX(periph);
    ch->CCR = LL_DMA_DIRECTION_MEMORY_TO_PERIPH | LL_DMA_MODE_NORMAL | LL_DMA_PERIPH_NOINCREMENT |
              LL_DMA_MEMORY_INCREMENT | LL_DMA_PDATAALIGN_BYTE | LL_DMA_MDATAALIGN_BYTE |
              LL_DMA_PRIORITY_MEDIUM | DMA_CCR_TCIE | DMA_CCR_TEIE | DMA_CCR_EN;

    // Wait briefly first; if DMA has not moved even one byte while TXE is set,
    // UART TX DMA requests are not serviced (e.g. emulator without DMAT).
    if(furi_semaphore_acquire(serial->tx_dma_sem, furi_ms_to_ticks(5)) != FuriStatusOk) {
        bool stalled = false;
        FURI_CRITICAL_ENTER();
        if(ch->CNDTR == buffer_size && LL_USART_IsActiveFlag_TXE(periph)) {
            ch->CCR = 0;
            DMA1->IFCR = cfg->tx_flags;
            LL_USART_DisableDMAReq_TX(periph);
            stalled = true;
        }
        FURI_CRITICAL_EXIT();

        if(stalled) {
            furi_hal_interrupt_set_isr(cfg->tx_dma_irq, NULL, NULL);
            serial->tx_dma_unsupported = true;
            serial->tx_dma_active = false;
            furi_hal_serial_tx(handle, buffer, buffer_size);
            if(wait_complete) {
                furi_hal_serial_tx_wait_complete(handle);
            }
            return;
        }

        furi_check(furi_semaphore_acquire(serial->tx_dma_sem, FuriWaitForever) == FuriStatusOk);
    }

    furi_hal_interrupt_set_isr(cfg->tx_dma_irq, NULL, NULL);

    if(wait_complete) {
        furi_hal_serial_wait_tc_it(id);
    }

    serial->tx_dma_active = false;
}

static void furi_hal_serial_event_init(FuriHalSerialHandle* handle, bool report_errors) {
    USART_TypeDef* periph = furi_hal_serial_config[handle->id].periph;
    LL_USART_EnableIT_IDLE(periph);
    if(report_errors) {
        LL_USART_EnableIT_ERROR(periph);
    }
}

static void furi_hal_serial_event_deinit(FuriHalSerialHandle* handle) {
    USART_TypeDef* periph = furi_hal_serial_config[handle->id].periph;
    if(LL_USART_IsEnabledIT_IDLE(periph)) LL_USART_DisableIT_IDLE(periph);
    if(LL_USART_IsEnabledIT_ERROR(periph)) LL_USART_DisableIT_ERROR(periph);
}

static void furi_hal_serial_async_rx_configure(
    FuriHalSerialHandle* handle,
    FuriHalSerialAsyncRxCallback callback,
    void* context) {
    const FuriHalSerialId id = handle->id;
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];

    // Disable RXFNE interrupts before unsetting the user callback that reads data
    // Otherwise interrupt runs without reading data and without clearing RXFNE flag
    // This would cause a system hang as the same interrupt runs in loop forever
    if(!callback) {
        LL_USART_DisableIT_RXNE_RXFNE(periph);
        furi_hal_interrupt_set_isr(cfg->uart_irq, NULL, NULL);
        furi_hal_serial_deinit_dma_rx(id);
    }

    // Handle must be configured before enabling RX interrupt
    // as it might be triggered right away on a misconfigured handle
    furi_hal_serial[id].rx_byte_callback = callback;
    furi_hal_serial[id].handle = handle;
    furi_hal_serial[id].rx_dma_callback = NULL;
    furi_hal_serial[id].context = context;

    if(callback) {
        furi_hal_serial_deinit_dma_rx(id);
        furi_hal_interrupt_set_isr(
            cfg->uart_irq, furi_hal_serial_irq_callback, (void*)(uintptr_t)id);
        LL_USART_EnableIT_RXNE_RXFNE(periph);
    }
}

void furi_hal_serial_async_rx_start(
    FuriHalSerialHandle* handle,
    FuriHalSerialAsyncRxCallback callback,
    void* context,
    bool report_errors) {
    furi_check(handle);
    furi_check(callback);

    furi_hal_serial_event_init(handle, report_errors);
    furi_hal_serial_async_rx_configure(handle, callback, context);

    // Assign different functions to different UARTs
    furi_check(
        furi_hal_serial[FuriHalSerialIdUsart].rx_byte_callback !=
        furi_hal_serial[FuriHalSerialIdLpuart].rx_byte_callback);
}

void furi_hal_serial_async_rx_stop(FuriHalSerialHandle* handle) {
    furi_check(handle);
    furi_hal_serial_event_deinit(handle);
    furi_hal_serial_async_rx_configure(handle, NULL, NULL);
}

bool furi_hal_serial_async_rx_available(FuriHalSerialHandle* handle) {
    furi_check(FURI_IS_IRQ_MODE());
    furi_check(handle->id < FuriHalSerialIdMax);

    if(handle->id == FuriHalSerialIdUsart) {
        return LL_USART_IsActiveFlag_RXNE_RXFNE(USART1);
    } else {
        return LL_LPUART_IsActiveFlag_RXNE_RXFNE(LPUART1);
    }
}

uint8_t furi_hal_serial_async_rx(FuriHalSerialHandle* handle) {
    furi_check(FURI_IS_IRQ_MODE());
    furi_check(handle->id < FuriHalSerialIdMax);

    if(handle->id == FuriHalSerialIdUsart) {
        return LL_USART_ReceiveData8(USART1);
    }
    return LL_LPUART_ReceiveData8(LPUART1);
}

static size_t furi_hal_serial_dma_bytes_available(FuriHalSerialId ch) {
    furi_check(ch < FuriHalSerialIdMax);
    const size_t dma_remain = furi_hal_serial_dma_cfg[ch].rx_ch->CNDTR;

    furi_hal_serial[ch].buffer_rx_index_write = FURI_HAL_SERIAL_DMA_BUFFER_SIZE - dma_remain;
    if(furi_hal_serial[ch].buffer_rx_index_write >= furi_hal_serial[ch].buffer_rx_index_read) {
        return furi_hal_serial[ch].buffer_rx_index_write -
               furi_hal_serial[ch].buffer_rx_index_read;
    } else {
        return FURI_HAL_SERIAL_DMA_BUFFER_SIZE - furi_hal_serial[ch].buffer_rx_index_read +
               furi_hal_serial[ch].buffer_rx_index_write;
    }
}

static uint8_t furi_hal_serial_dma_rx_read_byte(FuriHalSerialHandle* handle) {
    uint8_t data = 0;
    data =
        furi_hal_serial[handle->id].buffer_rx_ptr[furi_hal_serial[handle->id].buffer_rx_index_read];
    furi_hal_serial[handle->id].buffer_rx_index_read++;
    if(furi_hal_serial[handle->id].buffer_rx_index_read >= FURI_HAL_SERIAL_DMA_BUFFER_SIZE) {
        furi_hal_serial[handle->id].buffer_rx_index_read = 0;
    }
    return data;
}

size_t furi_hal_serial_dma_rx(FuriHalSerialHandle* handle, uint8_t* data, size_t len) {
    furi_check(FURI_IS_IRQ_MODE());
    furi_check(furi_hal_serial[handle->id].buffer_rx_ptr != NULL);
    size_t i = 0;
    size_t available = furi_hal_serial_dma_bytes_available(handle->id);
    if(available < len) {
        len = available;
    }
    for(i = 0; i < len; i++) {
        data[i] = furi_hal_serial_dma_rx_read_byte(handle);
    }
    return i;
}

static void furi_hal_serial_dma_configure(
    FuriHalSerialHandle* handle,
    FuriHalSerialDmaRxCallback callback,
    void* context) {
    const FuriHalSerialId id = handle->id;
    USART_TypeDef* periph = furi_hal_serial_config[id].periph;
    const FuriHalSerialDmaConfig* cfg = &furi_hal_serial_dma_cfg[id];

    // Disable RXFNE interrupts before unsetting the user callback that reads data
    // Otherwise interrupt runs without reading data and without clearing RXFNE flag
    // This would cause a system hang as the same interrupt runs in loop forever
    if(!callback) {
        LL_USART_DisableIT_RXNE_RXFNE(periph);
        furi_hal_interrupt_set_isr(cfg->uart_irq, NULL, NULL);
        furi_hal_serial_deinit_dma_rx(id);
    }

    // Handle must be configured before enabling RX interrupt
    // as it might be triggered right away on a misconfigured handle
    furi_hal_serial[id].rx_byte_callback = NULL;
    furi_hal_serial[id].handle = handle;
    furi_hal_serial[id].rx_dma_callback = callback;
    furi_hal_serial[id].context = context;

    if(callback) {
        furi_hal_serial_init_dma_rx(id);
        furi_hal_interrupt_set_isr(
            cfg->uart_irq, furi_hal_serial_irq_callback, (void*)(uintptr_t)id);
    }
}

void furi_hal_serial_dma_rx_start(
    FuriHalSerialHandle* handle,
    FuriHalSerialDmaRxCallback callback,
    void* context,
    bool report_errors) {
    furi_check(handle);
    furi_check(callback);

    furi_hal_serial_event_init(handle, report_errors);
    furi_hal_serial_dma_configure(handle, callback, context);

    // Assign different functions to different UARTs
    furi_check(
        furi_hal_serial[FuriHalSerialIdUsart].rx_dma_callback !=
        furi_hal_serial[FuriHalSerialIdLpuart].rx_dma_callback);
}

void furi_hal_serial_dma_rx_stop(FuriHalSerialHandle* handle) {
    furi_check(handle);
    furi_hal_serial_event_deinit(handle);
    furi_hal_serial_dma_configure(handle, NULL, NULL);
}

void furi_hal_serial_enable_direction(
    FuriHalSerialHandle* handle,
    FuriHalSerialDirection direction) {
    furi_check(handle);
    furi_check(handle->id < FuriHalSerialIdMax);
    furi_check(direction < FuriHalSerialDirectionMax);

    USART_TypeDef* periph = furi_hal_serial_config[handle->id].periph;
    furi_hal_serial_config[handle->id].enable[direction](periph);

    const GpioPin* gpio = furi_hal_serial_config[handle->id].gpio[direction];
    const GpioAltFn alt_fn = furi_hal_serial_config[handle->id].alt_fn;

    furi_hal_gpio_init_ex(
        gpio, GpioModeAltFunctionPushPull, GpioPullUp, GpioSpeedVeryHigh, alt_fn);
}

void furi_hal_serial_disable_direction(
    FuriHalSerialHandle* handle,
    FuriHalSerialDirection direction) {
    furi_check(handle);
    furi_check(handle->id < FuriHalSerialIdMax);
    furi_check(direction < FuriHalSerialDirectionMax);

    USART_TypeDef* periph = furi_hal_serial_config[handle->id].periph;
    furi_hal_serial_config[handle->id].disable[direction](periph);

    const GpioPin* gpio = furi_hal_serial_config[handle->id].gpio[direction];

    furi_hal_gpio_init(gpio, GpioModeAnalog, GpioPullNo, GpioSpeedLow);
}

const GpioPin*
    furi_hal_serial_get_gpio_pin(FuriHalSerialHandle* handle, FuriHalSerialDirection direction) {
    furi_check(handle);
    furi_check(handle->id < FuriHalSerialIdMax);
    furi_check(direction < FuriHalSerialDirectionMax);

    return furi_hal_serial_config[handle->id].gpio[direction];
}
