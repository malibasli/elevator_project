/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "usb_device.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "load_sensor.h"
#include "speed_ref.h"
#include "speed_ref_hw.h"
#include "io_panel.h"
#include "io_panel_hw.h"
#include "blackbox.h"
#include "blackbox_hw.h"
#include "ring_buffer.h"
#include "protocol.h"
#include "elevator.h"
#include "usbd_cdc_if.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* 1 = adim adim donanim testi (FSM yok), 0 = gercek uygulama (FSM) */
#define APP_MODE_TEST_HW   0
/* 1 = LED + segment testi, 0 = normal calisma */
#define OUTPUT_TEST   0

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
ADC_HandleTypeDef hadc1;

I2C_HandleTypeDef hi2c1;

TIM_HandleTypeDef htim2;
TIM_HandleTypeDef htim3;
//Kalıp (TIM_HandleTypeDef): HAL kütüphanesinde tanımlı bir veri tipidir;
//içinde zamanlayıcının donanım adresi (TIM2), sayıcı ayarları (Init),
//kanal durumları ve meşguliyet bayrakları bulunur.

/* USER CODE BEGIN PV */
LoadInfo_t g_load;      /* debugger'da izlemek icin global */

volatile uint16_t g_raw;     /* ham ADC (0-4095) */
volatile uint16_t g_avg;     /* filtrelenmis ham deger */

BbData_t g_bb;          /* debugger'da izlemek icin kara kutu kopyasi */

RingBuf_t         g_usb_rx;        /* usbd_cdc_if.c doldurur */
volatile uint8_t  g_usb_tx_busy;   /* CDC_TransmitCplt_FS temizler */
volatile uint32_t g_tick10;        /* TIM3 her 10 ms artirir */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_ADC1_Init(void);
static void MX_I2C1_Init(void);
static void MX_TIM2_Init(void);
static void MX_TIM3_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ---------- Protokol islemcileri (hepsi main baglaminda cagrilir) ---------- */
static void h_get_status(ProtoStatus_t *s)
{
    s->floor   = El_Floor();
    s->load_kg = g_load.load_kg;
    s->vref_mv = SpeedRef_HwGetMv();
    s->state   = El_State();

    /* sensor arizasi varsa PC'ye bildir; yuk degeri gecersiz -> 0 */
    LoadFault_t flt = LoadSensor_GetFault();
    if (flt != LS_FAULT_NONE) {
        s->load_kg = 0u;
        s->state   = (flt == LS_FAULT_OPEN) ? PSTATE_FAULT_OPEN : PSTATE_FAULT_SHORT;
    }
}

static ProtoCallResult_t h_call(uint8_t f)
{
    switch (El_Call(f)) {
    case EL_CALL_OK:       return PROTO_CALL_OK;
    case EL_CALL_OVERLOAD: return PROTO_CALL_OVERLOAD;
    default:               return PROTO_CALL_LOCKED;
    }
}

static void h_stop(void) { SpeedRef_HwKill(); El_Stop(); }
static uint8_t h_clr(void)
{
    uint8_t pressed = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0) == GPIO_PIN_RESET) ? 1u : 0u;
    /* ariza suruyorsa CLR reddedilir (buton basili gibi) */
    uint8_t faulty = (LoadSensor_GetFault() != LS_FAULT_NONE) ? 1u : 0u;
    return El_Clr((uint8_t)(pressed | faulty));
}

static void h_get_log(ProtoLog_t *l)
{
    const BbData_t *b = Bb_Get();               /* RAM aynasi = EEPROM ile ayni kayit */
    l->last_floor = b->last_floor;
    l->trips      = b->trips;
    l->alarms     = b->alarms;
}
static uint8_t h_get_evt(void) { return El_TakeNotice(); }
static const ProtoHandlers_t g_handlers = { h_get_status, h_call, h_stop, h_clr, h_get_log, h_get_evt };

/* ---------- USB komut dongusu: bloklamaz ---------- */
#define COMM_TX_TIMEOUT_MS  50u
static ProtoLine_t rx_line;
static char        tx_buf[PROTO_RESP_MAX];
static uint16_t    tx_len;
static uint32_t    tx_t0;

static void Comm_Task(void)
{
    uint8_t c;

    /* A) onceki gonderim takildiysa (host kopmus) birak */
    if (g_usb_tx_busy && (HAL_GetTick() - tx_t0) >= COMM_TX_TIMEOUT_MS) g_usb_tx_busy = 0;

    /* B) bekleyen yanit varsa gondermeyi dene; bitmeden yeni satir isleme */
    if (tx_len) {
        if (!g_usb_tx_busy && CDC_Transmit_FS((uint8_t *)tx_buf, tx_len) == USBD_OK) {
            g_usb_tx_busy = 1; tx_len = 0; tx_t0 = HAL_GetTick();
        } else if ((HAL_GetTick() - tx_t0) >= COMM_TX_TIMEOUT_MS) {
            tx_len = 0;                          /* host yok: yaniti at */
        }
        return;
    }
    if (g_usb_tx_busy) return;

    /* C) ring buffer'dan bir satir cikar, tek yanit uret */
    while (Rb_Get(&g_usb_rx, &c)) {
        ProtoLineResult_t r = Proto_LineFeed(&rx_line, c);
        if (r == PROTO_LINE_NONE) continue;

        El_PcSeen();                             /* handler'dan ONCE: kilit varsa kalksin */
        if (r == PROTO_LINE_READY)
            tx_len = Proto_Handle(rx_line.line, &g_handlers, tx_buf, sizeof tx_buf);
        else
            tx_len = Proto_ErrInvalid(tx_buf, sizeof tx_buf);
        Proto_LineInit(&rx_line);
        tx_t0 = HAL_GetTick();
        break;
    }
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_ADC1_Init();
  MX_I2C1_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_USB_DEVICE_Init();
  /* USER CODE BEGIN 2 */
  Rb_Init(&g_usb_rx);
  Proto_LineInit(&rx_line);

  LoadSensor_Init();
  SpeedRef_HwInit();                         /* PWM'i de baslatir (CCR=0) */
  IoPanel_HwInit();

  BlackBox_HwInit();                         /* EEPROM'dan son konumu oku */
  El_Init(Bb_Get()->last_floor);
  IoPanel_HwShowFloor(El_Floor());

  HAL_ADC_Start_IT(&hadc1);                  /* ADC'yi TIM3 TRGO tetigine hazirla */
  HAL_TIM_Base_Start_IT(&htim3);             /* kesme EN SON, bir kez baslar */
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
#if OUTPUT_TEST
      {
          static const struct { GPIO_TypeDef *p; uint16_t pin; } sg[7] = {
              {GPIOA,GPIO_PIN_2},{GPIOA,GPIO_PIN_3},{GPIOA,GPIO_PIN_4},
              {GPIOA,GPIO_PIN_5},{GPIOA,GPIO_PIN_6},{GPIOA,GPIO_PIN_7},
              {GPIOB,GPIO_PIN_10}
          };
          static const uint8_t pattern[] = {
              IOP_LED_UP, IOP_LED_DOWN, IOP_LED_DOOR, IOP_LED_ALARM,
              IOP_LED_UP | IOP_LED_DOWN | IOP_LED_DOOR | IOP_LED_ALARM,
              0
          };
          static uint32_t t_seg, t_led, t_ee;
          static uint8_t  s, step;
          static uint8_t  ee_state, ee_ok;
          static uint8_t  wr[2], rd[2];

          /* ---- EEPROM testi: acilista bir kez ---- */
          if (ee_state == 0u) {                  /* oku, artir, yaz */
              ee_state = 2u;                     /* hata olursa sonuca atla */
              if (HAL_I2C_Mem_Read(&hi2c1, 0xA0, 0x10, I2C_MEMADD_SIZE_8BIT,
                                   rd, 2, 20) == HAL_OK) {
                  wr[0] = 0x5A;
                  wr[1] = (rd[0] == 0x5A) ? (uint8_t)((rd[1] + 1u) & 3u) : 0u;
                  if (HAL_I2C_Mem_Write(&hi2c1, 0xA0, 0x10, I2C_MEMADD_SIZE_8BIT,
                                        wr, 2, 20) == HAL_OK)
                      ee_state = 1u;
              }
              t_ee = HAL_GetTick();
          }
          if (ee_state == 1u && (HAL_GetTick() - t_ee) >= 10u) {   /* geri oku */
              ee_ok = (HAL_I2C_Mem_Read(&hi2c1, 0xA0, 0x10, I2C_MEMADD_SIZE_8BIT,
                                        rd, 2, 20) == HAL_OK
                       && rd[0] == wr[0] && rd[1] == wr[1]) ? 1u : 0u;
              ee_state = 2u;
              t_ee = HAL_GetTick();
          }
          if (ee_state == 1u) continue;          /* yazma suruyor */
          if (ee_state == 2u) {                  /* sonucu 5 s goster */
              IoPanel_HwSetLeds(ee_ok ? (IOP_LED_UP | IOP_LED_DOWN) : IOP_LED_ALARM);
              IoPanel_HwShowFloor(ee_ok ? wr[1] : 4u);   /* 4 = tire */
              if ((HAL_GetTick() - t_ee) >= 5000u) ee_state = 3u;
              continue;
          }

          /* ---- LED + segment + buton testi ---- */
          if ((HAL_GetTick() - t_seg) >= 800u) {
              t_seg = HAL_GetTick();
              s = (uint8_t)((s + 1u) % 7u);
          }
          if ((HAL_GetTick() - t_led) >= 1000u) {
              t_led = HAL_GetTick();
              step = (uint8_t)((step + 1u) % sizeof pattern);
          }

          uint8_t leds = 0, num = 0;
          if (IoPanel_IsPressed(IOP_BTN_UP))    { leds |= IOP_LED_UP;    num = 1; }
          if (IoPanel_IsPressed(IOP_BTN_DOWN))  { leds |= IOP_LED_DOWN;  num = 2; }
          if (IoPanel_IsPressed(IOP_BTN_ESTOP)) { leds |= IOP_LED_ALARM; num = 3; }

          if (num != 0u) {
              IoPanel_HwSetLeds(leds);
              IoPanel_HwShowFloor(num);
          } else {
              IoPanel_HwSetLeds(pattern[step]);
              for (uint8_t i = 0; i < 7; i++)
                  HAL_GPIO_WritePin(sg[i].p, sg[i].pin,
                                    (i == s) ? GPIO_PIN_RESET : GPIO_PIN_SET);
          }
          continue;
      }
#endif



    LoadSensor_GetInfo(&g_load);
    g_raw = LoadSensor_GetRaw();
    g_avg = LoadSensor_GetRawAvg();

#if APP_MODE_TEST_HW
    /* ---- DONANIM TEST MODU: onceki tum modullerin testi burada ---- */
    SpeedRef_HwSetMv(SpeedRef_TargetMv(g_load.cls));

    {
        uint8_t ev = IoPanel_HwTakeEvents();

        if (ev & IOP_BTN_MASK(IOP_BTN_UP)) {
            t_floor = (uint8_t)((t_floor + 1u) & 3u);
            IoPanel_HwShowFloor(t_floor);
            Bb_NoteFloor(t_floor);
            Bb_NoteTrip();
        }
        if (ev & IOP_BTN_MASK(IOP_BTN_DOWN)) {
            t_floor = (uint8_t)((t_floor + 3u) & 3u);
            IoPanel_HwShowFloor(t_floor);
            Bb_NoteFloor(t_floor);
            Bb_NoteTrip();
        }
        if (ev & IOP_BTN_MASK(IOP_BTN_ESTOP)) {
            Bb_NoteAlarm();
        }

        t_leds = 0;
        if (IoPanel_IsPressed(IOP_BTN_UP))   t_leds |= IOP_LED_UP;
        if (IoPanel_IsPressed(IOP_BTN_DOWN)) t_leds |= IOP_LED_DOWN;
        if (g_load.cls == LOAD_HEAVY)        t_leds |= IOP_LED_DOOR;
        if (g_load.cls == LOAD_OVER || IoPanel_IsPressed(IOP_BTN_ESTOP))
                                             t_leds |= IOP_LED_ALARM;
        IoPanel_HwSetLeds(t_leds);
    }
#else
    /* ---- GERCEK UYGULAMA ---- */
    {
        static uint32_t tick_seen;
        static uint8_t  shown = 0xFFu;

        if (tick_seen != g_tick10) {
            while (tick_seen != g_tick10) {            /* kacan tick'i telafi et */
                uint8_t ev = IoPanel_HwTakeEvents();
                ElIn_t in;
                in.load_cls = g_load.cls;
                in.up_ev    = (ev & IOP_BTN_MASK(IOP_BTN_UP))   ? 1u : 0u;
                in.down_ev  = (ev & IOP_BTN_MASK(IOP_BTN_DOWN)) ? 1u : 0u;
                El_Tick(&in);
                tick_seen++;
            }

            /* hiz referansi; EXTI ile yaris olursa hemen geri sifirla */
            SpeedRef_HwSetMv(El_SpeedMv(g_load.cls));
            if (El_EstopLatched()) SpeedRef_HwKill();

            /* kara kutu olaylari (main baglami) */
            uint8_t e = El_TakeEvents();
            if (e & EL_EV_TRIP)  Bb_NoteTrip();
            if (e & EL_EV_ALARM) Bb_NoteAlarm();
            Bb_NoteFloor(El_Floor());

            /* 7-segment sadece degisince (kilitli iken '-' goster) */
            uint8_t disp = (El_State() == PSTATE_LOCKED) ? 4u : El_Floor();
            if (shown != disp) { shown = disp; IoPanel_HwShowFloor(shown); }


            /* LED'ler */
            ProtoState_t st = El_State();
            uint8_t leds = 0;
            if (st == PSTATE_MOVING)
                leds |= (El_Dir() > 0) ? IOP_LED_UP : IOP_LED_DOWN;
            if (st == PSTATE_DOOR || st == PSTATE_OVERLOAD)  leds |= IOP_LED_DOOR;
            if (st == PSTATE_OVERLOAD || st == PSTATE_LOCKED) leds |= IOP_LED_ALARM;
            IoPanel_HwSetLeds(leds);
        }
    }
#endif

    Comm_Task();                       /* USB komutlari: bloklamaz */
    g_bb = *Bb_Get();
    BlackBox_HwTask();
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 25;
  RCC_OscInitStruct.PLL.PLLN = 192;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_3) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief ADC1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_ADC1_Init(void)
{

  /* USER CODE BEGIN ADC1_Init 0 */

  /* USER CODE END ADC1_Init 0 */

  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC1_Init 1 */

  /* USER CODE END ADC1_Init 1 */

  /** Configure the global features of the ADC (Clock, Resolution, Data Alignment and number of conversion)
  */
  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;
  hadc1.Init.Resolution = ADC_RESOLUTION_12B;
  hadc1.Init.ScanConvMode = DISABLE;
  hadc1.Init.ContinuousConvMode = DISABLE;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
  hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIGCONV_T3_TRGO;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.NbrOfConversion = 1;
  hadc1.Init.DMAContinuousRequests = DISABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure for the selected ADC regular channel its corresponding rank in the sequencer and its sample time.
  */
  sConfig.Channel = ADC_CHANNEL_0;
  sConfig.Rank = 1;
  sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN ADC1_Init 2 */

  /* USER CODE END ADC1_Init 2 */

}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 100000;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief TIM2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM2_Init(void)
{

  /* USER CODE BEGIN TIM2_Init 0 */

  /* USER CODE END TIM2_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM2_Init 1 */

  /* USER CODE END TIM2_Init 1 */
  htim2.Instance = TIM2;
  htim2.Init.Prescaler = 0;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 4799;
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim2, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim2, &sConfigOC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM2_Init 2 */

  /* USER CODE END TIM2_Init 2 */
  HAL_TIM_MspPostInit(&htim2);

}

/**
  * @brief TIM3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM3_Init(void)
{

  /* USER CODE BEGIN TIM3_Init 0 */

  /* USER CODE END TIM3_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};

  /* USER CODE BEGIN TIM3_Init 1 */

  /* USER CODE END TIM3_Init 1 */
  htim3.Instance = TIM3;
  htim3.Init.Prescaler = 9599;
  htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim3.Init.Period = 99;
  htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim3, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_UPDATE;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM3_Init 2 */

  /* USER CODE END TIM3_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
/* USER CODE BEGIN MX_GPIO_Init_1 */
/* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, GPIO_PIN_2|GPIO_PIN_3|GPIO_PIN_4|GPIO_PIN_5
                          |GPIO_PIN_6|GPIO_PIN_7, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_10|GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_14
                          |GPIO_PIN_15, GPIO_PIN_RESET);

  /*Configure GPIO pin : PC13 */
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /*Configure GPIO pins : PA2 PA3 PA4 PA5
                           PA6 PA7 */
  GPIO_InitStruct.Pin = GPIO_PIN_2|GPIO_PIN_3|GPIO_PIN_4|GPIO_PIN_5
                          |GPIO_PIN_6|GPIO_PIN_7;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pin : PB0 */
  GPIO_InitStruct.Pin = GPIO_PIN_0;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : PB1 PB5 */
  GPIO_InitStruct.Pin = GPIO_PIN_1|GPIO_PIN_5;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /*Configure GPIO pins : PB10 PB12 PB13 PB14
                           PB15 */
  GPIO_InitStruct.Pin = GPIO_PIN_10|GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_14
                          |GPIO_PIN_15;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* EXTI interrupt init*/
  HAL_NVIC_SetPriority(EXTI0_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(EXTI0_IRQn);

/* USER CODE BEGIN MX_GPIO_Init_2 */
/* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM3) {
        g_tick10++;              /* FSM tick'i */
        IoPanel_HwSample();      /* buton ornekleme + debounce */
    }
}

/* TIM3 her 10 ms'de bu fonksiyonu cagirir.
 * ISR hijyeni: sadece tick sayaci, ADC baslatma ve buton ornekleme. */

/* ADC olcumu bitirince bu fonksiyon cagrilir */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        LoadSensor_PushSample((uint16_t)HAL_ADC_GetValue(hadc));

        /* sensor arizasi = acil stop: sadece register yazimi + bayrak */
        if (LoadSensor_GetFault() != LS_FAULT_NONE) {
            SpeedRef_HwKill();
            El_EstopIsr();
        }
    }
}

/* PB0 acil stop (EXTI0, NVIC onceligi 0).
 * ISR'de sadece register yazimi + bayrak: I2C / USB yok. */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == GPIO_PIN_0) {
        SpeedRef_HwKill();               /* CCR = 0 -> hiz referansi hemen 0 V */
        El_EstopIsr();                   /* kilit bayragi */
    }
}

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* Hiz referansi son degerde kalmasin: once PWM'i sifirla */
  if (htim2.Instance != 0) {
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, 0);
  }
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
