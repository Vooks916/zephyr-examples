#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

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
    const struct device *bluetooth_module = DEVICE_DT_GET(DT_NODELABEL(sercom4));

    if (!device_is_ready(ssd1306))
    {
        printk("SSD1306 not ready!");
    }

    if (!device_is_ready(bluetooth_module))
    {
        printk("Bluetooth Module not ready!\n");
    }

    /*
    uart_poll_out(bluetooth_module, '$');
    k_sleep(K_MSEC(5));
    uart_poll_out(bluetooth_module, '$');
    k_sleep(K_MSEC(5));
    uart_poll_out(bluetooth_module, '$');
    k_sleep(K_MSEC(5));*/

    uint8_t received_char;

    if (cfb_framebuffer_init(ssd1306))
    { // initialize cfb frame buffer to communicate with ssd1306
        return 0;
    }

    uart_irq_callback_user_data_set(uart_dev, uart_cb, NULL);
    uart_irq_rx_enable(uart_dev);

    printk("Beginning while loop...\n");
    while (1)
    {
        while (uart_poll_in(bluetooth_module, &received_char) == 0)
        {
            if (received_char == '\n')
            {
                // End of message
                rx_buffer[rx_index] = '\0';

                // Remove the preceding CR, if present
                if (rx_index > 0 && rx_buffer[rx_index - 1] == '\r')
                {
                    rx_buffer[rx_index - 1] = '\0';
                }

                // Update OLED only after receiving the message
                cfb_framebuffer_clear(ssd1306, true);
                cfb_print(ssd1306, rx_buffer, 0, 0);
                cfb_framebuffer_finalize(ssd1306);

                rx_index = 0;
            }
            else if (rx_index < RX_BUFFER_SIZE - 1)
            {
                rx_buffer[rx_index++] = received_char;
            }
        }
        cfb_framebuffer_finalize(ssd1306);

    }
}