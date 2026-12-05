#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

#define RX_BUFFER_SIZE 48 // amount of characters that can be displayed to the OLED

#if !DT_HAS_CHOSEN(zephyr_display)
#error "No suitable devicetree overlay specified"
#endif

static char rx_buffer[RX_BUFFER_SIZE];
static size_t rx_index = 0;

int main()
{
    // SSD1306 SETUP
    const struct device *ssd1306 = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    // BLUETOOTH SETUP
    const struct device *bluetooth_module = DEVICE_DT_GET(DT_ALIAS(ble_uart));

    if (!device_is_ready(ssd1306))
    {
        printk("SSD1306 not ready!");
    }

    if (!device_is_ready(bluetooth_module))
    {
        printk("Bluetooth Module not ready!\n");
    }

    if (cfb_framebuffer_init(ssd1306)) { // initialize cfb frame buffer to communicate with ssd1306
        return 0;
    }

    uint8_t received_char;

    while (1)
    {
        while (uart_poll_in(bluetooth_module, &received_char) == 0) {
            if (received_char == ';') { // end of message
                rx_buffer[rx_index] = '\0'; // add null terminator at end of message

                // Update OLED after receiving the full message
                cfb_framebuffer_clear(ssd1306, true);
                cfb_print(ssd1306, rx_buffer, 0, 0);
                cfb_framebuffer_finalize(ssd1306);

                rx_index = 0;
            }
            else if (rx_index < RX_BUFFER_SIZE - 1) { // continue reading message
                rx_buffer[rx_index++] = received_char;
            }
        }
    }
}