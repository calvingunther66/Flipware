#pragma once

#define ST25R3916_REG_OP_CONTROL        0x02U
#define ST25R3916_REG_MODE              0x03U
#define ST25R3916_REG_ISO14443A_NFC     0x05U
#define ST25R3916_REG_PASSIVE_TARGET    0x08U
#define ST25R3916_REG_RX_CONF1          0x0BU
#define ST25R3916_REG_RX_CONF2          0x0CU
#define ST25R3916_REG_RX_CONF3          0x0DU
#define ST25R3916_REG_RX_CONF4          0x0EU
#define ST25R3916_REG_MASK_RX_TIMER     0x0FU
#define ST25R3916_REG_TIMER_EMV_CONTROL 0x13U
#define ST25R3916_REG_CORR_CONF1        0x0CU
#define ST25R3916_REG_CORR_CONF2        0x0DU
#define ST25R3916_REG_NUM_TX_BYTES2     0x23U
#define ST25R3916_REG_AUX               0x25U
#define ST25R3916_REG_OVERSHOOT_CONF1   0x30U
#define ST25R3916_REG_OVERSHOOT_CONF2   0x31U
#define ST25R3916_REG_UNDERSHOOT_CONF1  0x32U
#define ST25R3916_REG_UNDERSHOOT_CONF2  0x33U

#define ST25R3916_REG_OP_CONTROL_en               (1U << 7)
#define ST25R3916_REG_OP_CONTROL_rx_en            (1U << 6)
#define ST25R3916_REG_OP_CONTROL_en_fd_auto_efd   (1U << 2)
#define ST25R3916_REG_MODE_targ_targ              (1U << 7)
#define ST25R3916_REG_MODE_om0                    (1U << 3)
#define ST25R3916_REG_MODE_om_mask                (0x78U)
#define ST25R3916_REG_MODE_om_iso14443a           (0x08U)
#define ST25R3916_REG_MODE_tr_am                  (1U << 2)
#define ST25R3916_REG_MODE_tr_am_ook              (0U)
#define ST25R3916_REG_ISO14443A_NFC_no_tx_par     (1U << 7)
#define ST25R3916_REG_ISO14443A_NFC_no_rx_par     (1U << 6)
#define ST25R3916_REG_ISO14443A_NFC_no_tx_par_off (0U)
#define ST25R3916_REG_ISO14443A_NFC_no_rx_par_off (0U)
#define ST25R3916_REG_PASSIVE_TARGET_fdel_2       (1U << 6)
#define ST25R3916_REG_PASSIVE_TARGET_fdel_0       (1U << 4)
#define ST25R3916_REG_PASSIVE_TARGET_d_ac_ap2p    (1U << 3)
#define ST25R3916_REG_PASSIVE_TARGET_d_212_424_1r (1U << 2)
#define ST25R3916_REG_PASSIVE_TARGET_d_106_ac_a   (1U << 0)
#define ST25R3916_REG_RX_CONF1_z600k              (1U << 0)
#define ST25R3916_REG_RX_CONF2_agc6_3             (1U << 0)
#define ST25R3916_REG_RX_CONF2_agc_m              (1U << 1)
#define ST25R3916_REG_RX_CONF2_agc_en             (1U << 2)
#define ST25R3916_REG_RX_CONF2_sqm_dyn            (1U << 3)
#define ST25R3916_REG_CORR_CONF1_corr_s0          (1U << 0)
#define ST25R3916_REG_CORR_CONF1_corr_s4          (1U << 4)
#define ST25R3916_REG_CORR_CONF1_corr_s6          (1U << 6)
#define ST25R3916_REG_TIMER_EMV_CONTROL_nrt_emv   (1U << 0)
#define ST25R3916_REG_AUX_no_crc_rx               (1U << 7)
#define ST25R3916_REG_AUX_nfc_id_mask             (3U << 2)
#define ST25R3916_REG_AUX_nfc_id_4bytes           (0U << 2)
#define ST25R3916_REG_AUX_nfc_id_7bytes           (1U << 2)

#define ST25R3916_CMD_STOP                 0xC2U
#define ST25R3916_CMD_TRANSMIT_WITHOUT_CRC 0xC5U
#define ST25R3916_CMD_TRANSMIT_REQA        0xC6U
#define ST25R3916_CMD_TRANSMIT_WUPA        0xC7U
#define ST25R3916_CMD_GOTO_SENSE           0xCDU
#define ST25R3916_CMD_GOTO_SLEEP           0xCEU
#define ST25R3916_CMD_UNMASK_RECEIVE_DATA  0xD2U
#define ST25R3916_CMD_CLEAR_FIFO           0xDBU
#define ST25R3916_CMD_TRANSPARENT_MODE     0xDCU

#define ST25R3916_IRQ_MASK_FWL     (1UL << 0)
#define ST25R3916_IRQ_MASK_TXE     (1UL << 1)
#define ST25R3916_IRQ_MASK_RXS     (1UL << 2)
#define ST25R3916_IRQ_MASK_RXE     (1UL << 3)
#define ST25R3916_IRQ_MASK_PAR     (1UL << 4)
#define ST25R3916_IRQ_MASK_CRC     (1UL << 5)
#define ST25R3916_IRQ_MASK_ERR1    (1UL << 6)
#define ST25R3916_IRQ_MASK_ERR2    (1UL << 7)
#define ST25R3916_IRQ_MASK_NRE     (1UL << 8)
#define ST25R3916_IRQ_MASK_EON     (1UL << 9)
#define ST25R3916_IRQ_MASK_EOF     (1UL << 10)
#define ST25R3916_IRQ_MASK_WU_A_X  (1UL << 11)
#define ST25R3916_IRQ_MASK_WU_A    (1UL << 12)
#define ST25R3916_IRQ_MASK_RXE_PTA (1UL << 13)
