use crate::board;
use kd32f328_pac::gpiof;

pub struct Flashlight {
    gpiob: &'static gpiof::RegisterBlock,
    on: bool,
}

impl Flashlight {
    pub fn new(gpiob: &'static gpiof::RegisterBlock) -> Self {
        board::init_flashlight_led(gpiob);
        Flashlight {
            gpiob,
            on: false,
        }
    }

    /// On or off (a module's lamp call, level 18)
    pub fn set(&mut self, on: bool) {
        self.on = on;
        board::set_flashlight_led(self.gpiob, on);
    }

    pub fn is_on(&self) -> bool {
        self.on
    }

    pub fn toggle(&mut self) {
        self.on = !self.on;
        board::set_flashlight_led(self.gpiob, self.on);
    }
}
