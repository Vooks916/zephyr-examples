#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

#if !DT_HAS_CHOSEN(zephyr_display)
#error "No suitable devicetree overlay specified"
#endif

int main() {

    //SSD1306 SETUP
    const struct device* ssd1306 = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
    //BLUETOOTH SETUP
    const struct device* bluetooth_module = DEVICE_DT_GET(DT_NODELABEL(sercom4));
    
	if (!device_is_ready(ssd1306)) {
		return 0;
	}

    if(!device_is_ready(bluetooth_module)){
        return 0;
    }
    
    uart_poll_out(bluetooth_module, '$');
    k_sleep(K_MSEC(5));
    uart_poll_out(bluetooth_module, '$');
    k_sleep(K_MSEC(5));
    uart_poll_out(bluetooth_module, '$');
    k_sleep(K_MSEC(5));

    if (cfb_framebuffer_init(ssd1306)) { // initialize cfb frame buffer to communicate with ssd1306
		return 0;
	}

    while(1){
        uint8_t font_width; //unused here, returns 10 pixels
        uint8_t font_height; //initially 16 pixels, used to select row # for text
        cfb_get_font_size(ssd1306, 0, &font_width, &font_height);

        cfb_framebuffer_clear(ssd1306, false);

		cfb_print(ssd1306, "Bluetooth", 0, 0);
		cfb_print(ssd1306, "------------", 0, font_height);
        cfb_print(ssd1306, "Received:", 0, font_height*2);
		cfb_print(ssd1306, "", 0, font_height*3); // last line possible with font_height

		cfb_framebuffer_finalize(ssd1306);
    }
}