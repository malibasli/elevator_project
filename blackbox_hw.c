#include "blackbox_hw.h"
#include "blackbox.h"
#include "main.h"

extern I2C_HandleTypeDef hi2c1;   /* main.c'de tanimli */

#define EE_ADDR          (0x50u << 1)   /* A2=A1=A0=GND -> 0xA0 */
#define EE_REC_ADDR      0x00u
#define EE_WRITE_MS      6u             /* tWR max 5 ms + pay */
#define EE_RETRY_MS      100u
#define EE_TIMEOUT_MS    20u

volatile uint32_t g_bb_err;             /* debugger icin: I2C hata sayaci */
volatile uint32_t g_bb_wr;              /* debugger icin: basarili yazma sayaci */
volatile uint32_t g_bb_rec;             /* debugger icin: I2C kurtarma sayaci */

static uint8_t  busy;
static uint32_t t_start;                /* mesgul/bekleme baslangici (ms) */
static uint32_t t_wait = EE_WRITE_MS;

/* STM32F4 I2C BUSY-kilitlenme erratasi: hata sonrasi periferali sifirla.
 * DeInit -> MspDeInit (pinler birakilir), Init -> SWRST + yeniden yapilandirma. */
static void i2c_recover(void)
{
    GPIO_InitTypeDef gpio = {0};
    g_bb_rec++;
    (void)HAL_I2C_DeInit(&hi2c1);

    /* EEPROM SDA'yi LOW tutuyorsa 9 saat darbesiyle hatti serbest birak */
    gpio.Pin   = GPIO_PIN_6;
    gpio.Mode  = GPIO_MODE_OUTPUT_OD;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &gpio);

    for (uint8_t i = 0; i < 9u; i++) {
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
        for (volatile uint16_t d = 0; d < 200u; d++) {}
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
        for (volatile uint16_t d = 0; d < 200u; d++) {}
    }
    (void)HAL_I2C_Init(&hi2c1);
}

uint8_t BlackBox_HwInit(void)
{
    uint8_t buf[BB_REC_SIZE] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    Bb_Init();
    if (HAL_I2C_Mem_Read(&hi2c1, EE_ADDR, EE_REC_ADDR, I2C_MEMADD_SIZE_8BIT,
                         buf, BB_REC_SIZE, EE_TIMEOUT_MS) != HAL_OK) {
        g_bb_err++;
        i2c_recover();
        return 0;                       /* EEPROM yok: varsayilanla devam, dirty=0 */
    }
    return Bb_Load(buf);
}

uint8_t BlackBox_HwBusy(void) { return busy; }

void BlackBox_HwTask(void)
{
    uint8_t buf[BB_REC_SIZE];

    if (busy) {
        if ((HAL_GetTick() - t_start) < t_wait) return;   /* bekleme: bloklamaz */
        busy = 0;
    }
    if (!Bb_TakeDirty(buf)) return;

    t_start = HAL_GetTick();
    if (HAL_I2C_Mem_Write(&hi2c1, EE_ADDR, EE_REC_ADDR, I2C_MEMADD_SIZE_8BIT,
                          buf, BB_REC_SIZE, EE_TIMEOUT_MS) == HAL_OK) {
        g_bb_wr++;
        t_wait = EE_WRITE_MS;
    } else {
        g_bb_err++;
        i2c_recover();                  /* bus takildiysa serbest birak */
        Bb_MarkDirty();                 /* sonra tekrar dene */
        t_wait = EE_RETRY_MS;
    }
    busy = 1;
}
