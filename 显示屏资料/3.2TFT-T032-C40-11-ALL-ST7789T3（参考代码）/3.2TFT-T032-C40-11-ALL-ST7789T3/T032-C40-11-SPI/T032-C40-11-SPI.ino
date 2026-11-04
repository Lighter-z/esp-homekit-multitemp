/********************金逸晨**************************
*****************T032-C40-11 IPS   模块 3.2寸  8PIN TFT TFT FOR Arduino*************
*****3----3SCK,   4----4SDA,      5---5RST,
      6---6DC,      7----7BLK
*********ST7789

从左往右，从上往下    240*320  16bit 5 6 5 RGB 模式  高位模式
********************************************************/
#define TFT_SCK_0  digitalWrite(3,LOW)             
#define TFT_SCK_1  digitalWrite(3,HIGH) 
#define TFT_SDA_0  digitalWrite(4,LOW)               
#define TFT_SDA_1  digitalWrite(4,HIGH)
#define TFT_RST_0  digitalWrite(5,LOW)               
#define TFT_RST_1  digitalWrite(5,HIGH)
#define TFT_DC_0  digitalWrite(6,LOW)               
#define TFT_DC_1  digitalWrite(6,HIGH)
#define TFT_CS_0  digitalWrite(7,LOW)               
#define  TFT_CS_1 digitalWrite(7,HIGH)
#define TFT_BL_0  digitalWrite(8,LOW)               
#define  TFT_BL_1 digitalWrite(8,HIGH)
void  IO_init(void )
{
pinMode(3,OUTPUT);//设置数字脚为输出
pinMode(4,OUTPUT);//设置数字脚为输出
pinMode(5,OUTPUT);//设置数字脚为输出
pinMode(6,OUTPUT);//设置数字脚为输出
pinMode(7,OUTPUT);//设置数字脚为输出
pinMode(8,OUTPUT);//设置数字脚为输出
}

#define DIS_DIR  0
#define     RED          0XF800	  //红色
#define     GREEN        0X07E0	  //绿色
#define     BLUE         0X001F	  //蓝色
#define     WHITE        0XFFFF	  //白色
#define     BLACK        0X0000  //黑色


#define TFT_COLUMN_NUMBER 240
#define TFT_LINE_NUMBER 320
#define TFT_COLUMN_OFFSET 0

#define PIC_NUM 28800     //图片数据大小

const unsigned char  *point;
const unsigned char chines_word[][32]=       //
{
{0x00,0x00,0xE4,0x3F,0x28,0x20,0x28,0x25,0x81,0x08,0x42,0x10,0x02,0x02,0x08,0x02,
0xE8,0x3F,0x04,0x02,0x07,0x07,0x84,0x0A,0x44,0x12,0x34,0x62,0x04,0x02,0x00,0x02},/*"深",0*/
{0x88,0x20,0x88,0x24,0x88,0x24,0x88,0x24,0x88,0x24,0xBF,0x24,0x88,0x24,0x88,0x24,
0x88,0x24,0x88,0x24,0x88,0x24,0xB8,0x24,0x87,0x24,0x42,0x24,0x40,0x20,0x20,0x20},/*"圳",1*/
{0x80,0x00,0x80,0x00,0x40,0x01,0x20,0x02,0x10,0x04,0x08,0x08,0xF4,0x17,0x83,0x60,
0x80,0x00,0xFC,0x1F,0x80,0x00,0x88,0x08,0x90,0x08,0x90,0x04,0xFF,0x7F,0x00,0x00},/*"金",2*/
{0x80,0x00,0x82,0x00,0x84,0x0F,0x44,0x08,0x20,0x04,0xF0,0x3F,0x27,0x22,0x24,0x22,
0xE4,0x3F,0x04,0x05,0x84,0x0C,0x84,0x54,0x44,0x44,0x24,0x78,0x0A,0x00,0xF1,0x7F},/*"逸",3*/
{0xF8,0x0F,0x08,0x08,0xF8,0x0F,0x08,0x08,0xF8,0x0F,0x00,0x00,0xFC,0x3F,0x04,0x00,
0xF4,0x1F,0x04,0x00,0xFC,0x7F,0x94,0x10,0x14,0x09,0x12,0x06,0x52,0x18,0x31,0x60},/*"晨",4*/
{0x80,0x00,0x80,0x00,0x80,0x00,0xFC,0x1F,0x84,0x10,0x84,0x10,0x84,0x10,0xFC,0x1F,
0x84,0x10,0x84,0x10,0x84,0x10,0xFC,0x1F,0x84,0x50,0x80,0x40,0x80,0x40,0x00,0x7F},/*"电",5*/
{0x00,0x00,0xFE,0x1F,0x00,0x08,0x00,0x04,0x00,0x02,0x80,0x01,0x80,0x00,0xFF,0x7F,
0x80,0x00,0x80,0x00,0x80,0x00,0x80,0x00,0x80,0x00,0x80,0x00,0xA0,0x00,0x40,0x00},/*"子",6*/
{0x00,0x00,0xE4,0x1F,0x48,0x10,0x48,0x10,0x41,0x10,0x82,0x08,0x92,0x08,0x90,0x08,
0x08,0x05,0x08,0x05,0x07,0x02,0x04,0x02,0x04,0x05,0x84,0x08,0x44,0x10,0x30,0x60},/*"汉",7*/
{0x40,0x00,0x80,0x00,0xFE,0x7F,0x02,0x40,0x01,0x20,0xF8,0x07,0x00,0x02,0x00,0x01,
0x80,0x00,0xFF,0x7F,0x80,0x00,0x80,0x00,0x80,0x00,0x80,0x00,0xA0,0x00,0x40,0x00},/*"字",8*/
{0x00,0x01,0x04,0x02,0xE8,0x3F,0x28,0x20,0x01,0x00,0xC2,0x1F,0x02,0x02,0xC8,0x1F,
0x48,0x12,0xC4,0x1F,0x47,0x12,0xC4,0x1F,0x04,0x00,0x84,0x08,0x44,0x10,0x20,0x20},/*"演",9*/
{0x00,0x00,0xFC,0x1F,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x7F,0x80,0x00,
0x80,0x00,0x88,0x08,0x88,0x10,0x84,0x20,0x82,0x40,0x81,0x40,0xA0,0x00,0x40,0x00},/*"示",10*/


};


void delay_us(unsigned int _us_time)
{       
  unsigned char x=0;
  for(;_us_time>0;_us_time--)
  {
    x++;
  }
}

/*************TFT配置函数*******************
SCL空闲时低电平，第一个上升沿采样
模拟TFT
******************************************/

/**************************TFT模块发送函数************************************************

 *************************************************************************/
void TFT_Send(unsigned  char byte)				//向液晶屏写一个8位数据
{
  
  unsigned char counter;
 
  for(counter=0;counter<8;counter++)
  { 
    TFT_SCK_0;		  
    if((byte&0x80)==0)
    {
      TFT_SDA_0;
    }
    else TFT_SDA_1;
    byte=byte<<1;	
    TFT_SCK_1;		
  }		
	TFT_SCK_0;
}


void TFT_SEND_CMD(unsigned char o_command)
  {
    TFT_CS_0;
    TFT_DC_0;
    TFT_Send(o_command);
    TFT_CS_1;
    //TFT_DC_1;
  }
  //向液晶屏写一个8位数据
void TFT_SEND_DATA(unsigned  int o_data)
  { 
    TFT_CS_0;
    TFT_DC_1;
    TFT_Send(o_data);
    TFT_CS_1;
    TFT_DC_0;
   }
void TFT_SET_ADD(unsigned  int X,unsigned int Y,unsigned  int X_END,unsigned int Y_END)
{	

            //判断地址是否合法
    if((X_END>(TFT_COLUMN_NUMBER-1))|| (X>(TFT_COLUMN_NUMBER-1)) )      //横向向显示    //超出x地址范围
    {
        X_END = (TFT_COLUMN_NUMBER-1);
            //X = 0;
    }   
    if ((Y_END > (TFT_LINE_NUMBER-1) )||(Y > (TFT_LINE_NUMBER-1) ))       //超出Y范围
    {
            //Y = 0;                          //移动到第一行
            Y_END =  ( TFT_LINE_NUMBER-1);
                
    }
	TFT_SEND_CMD(0x2A);     //窗口地址横向                   
    TFT_SEND_DATA(X>>8);     
    TFT_SEND_DATA(X);//start column
	TFT_SEND_DATA(X_END>>8);     
    TFT_SEND_DATA(X_END);//start column
	TFT_SEND_CMD(0x2B);     //窗口地址纵向                   
    TFT_SEND_DATA(Y>>8);     
    TFT_SEND_DATA(Y);		//start row
    TFT_SEND_DATA(Y_END>>8);     
    TFT_SEND_DATA(Y_END);		//start row
    TFT_SEND_CMD(0x2C);     //写入数据   
}  
void TFT_Clear(unsigned int back_c)									//清除液晶数据，刷黑
  {
    unsigned int ROW=0,column=0;
	TFT_SET_ADD(0x0000,0x0000,TFT_COLUMN_NUMBER-1,TFT_LINE_NUMBER-1);//纵向
    for(ROW=0;ROW<TFT_LINE_NUMBER;ROW++)             //ROW loop
      { 
          for(column=0;column<TFT_COLUMN_NUMBER;column++)  //column loop
            {     
				TFT_SEND_DATA(back_c>>8);
				TFT_SEND_DATA(back_c);
            }
      }
  }

void TFT_Init(void)        
  {
	  
	TFT_RST_0;
	delay(100);
	TFT_RST_1;
	delay(120);
//-----------------------ST7789V Frame rate setting-----------------//
//************************************************
                TFT_SEND_CMD(0x3A);        //65k mode
                TFT_SEND_DATA(0x05);
                TFT_SEND_CMD(0xC5); 		//VCOM
                TFT_SEND_DATA(0x1A);
                TFT_SEND_CMD(0x36);                 // 屏幕显示方向设置
                TFT_SEND_DATA(0x00);
	  //调整显示方向  MY,MX,MV,ML,RGB,MH,X,X       row-order，column-order，row/column exchange，
//	   #if (DIS_DIR == 0)                   //正常竖显
 //           TFT_SEND_DATA(0x00);
 //       #elif (DIS_DIR == 1)                   //旋转90度显示
//            TFT_SEND_DATA(0xA0);
//        #elif (DIS_DIR == 2)                   //旋转180度显示
//            TFT_SEND_DATA(0xC0);
 //       #elif(DIS_DIR == 3)                   //旋转270度显示
 //           TFT_SEND_DATA(0x60);
//        #endif      
                //-------------ST7789V Frame rate setting-----------//
                TFT_SEND_CMD(0xb2);		//Porch Setting
                TFT_SEND_DATA(0x05);
                TFT_SEND_DATA(0x05);
                TFT_SEND_DATA(0x00);
                TFT_SEND_DATA(0x33);
                TFT_SEND_DATA(0x33);

                TFT_SEND_CMD(0xb7);			//Gate Control
                TFT_SEND_DATA(0x05);			//12.2v   -10.43v
                //--------------ST7789V Power setting---------------//
                TFT_SEND_CMD(0xBB);//VCOM
                TFT_SEND_DATA(0x3F);

                TFT_SEND_CMD(0xC0); //Power control
                TFT_SEND_DATA(0x2c);

                TFT_SEND_CMD(0xC2);		//VDV and VRH Command Enable
                TFT_SEND_DATA(0x01);

                TFT_SEND_CMD(0xC3);			//VRH Set
                TFT_SEND_DATA(0x0F);		//4.3+( vcom+vcom offset+vdv)

                TFT_SEND_CMD(0xC4);			//VDV Set
                TFT_SEND_DATA(0x20);				//0v

                TFT_SEND_CMD(0xC6);				//Frame Rate Control in Normal Mode
                TFT_SEND_DATA(0X01);			//111Hz

                TFT_SEND_CMD(0xd0);				//Power Control 1
                TFT_SEND_DATA(0xa4);
                TFT_SEND_DATA(0xa1);

                TFT_SEND_CMD(0xE8);				//Power Control 1
                TFT_SEND_DATA(0x03);

                TFT_SEND_CMD(0xE9);				//Equalize time control
                TFT_SEND_DATA(0x09);
                TFT_SEND_DATA(0x09);
                TFT_SEND_DATA(0x08);
                //---------------ST7789V gamma setting-------------//
                TFT_SEND_CMD(0xE0); //Set Gamma
                TFT_SEND_DATA(0xD0);
                TFT_SEND_DATA(0x05);
                TFT_SEND_DATA(0x09);
                TFT_SEND_DATA(0x09);
                TFT_SEND_DATA(0x08);
                TFT_SEND_DATA(0x14);
                TFT_SEND_DATA(0x28);
                TFT_SEND_DATA(0x33);
                TFT_SEND_DATA(0x3F);
                TFT_SEND_DATA(0x07);
                TFT_SEND_DATA(0x13);
                TFT_SEND_DATA(0x14);
                TFT_SEND_DATA(0x28);
                TFT_SEND_DATA(0x30);
                 
                TFT_SEND_CMD(0XE1); //Set Gamma
                TFT_SEND_DATA(0xD0);
                TFT_SEND_DATA(0x05);
                TFT_SEND_DATA(0x09);
                TFT_SEND_DATA(0x09);
                TFT_SEND_DATA(0x08);
                TFT_SEND_DATA(0x03);
                TFT_SEND_DATA(0x24);
                TFT_SEND_DATA(0x32);
                TFT_SEND_DATA(0x32);
                TFT_SEND_DATA(0x3B);
                TFT_SEND_DATA(0x14);
                TFT_SEND_DATA(0x13);
                TFT_SEND_DATA(0x28);
                TFT_SEND_DATA(0x2F);

                TFT_SEND_CMD(0x20); 		//正显
	TFT_SEND_CMD(0x11); //Exit Sleep // 退出睡眠模式
	delay(120); 
	TFT_SEND_CMD(0x29); //Display on // 开显示
  }
void display_char16_16(unsigned int x,unsigned int y,unsigned long color,unsigned char word_serial_number)
{
   unsigned int column;
  unsigned char tm=0,temp=0,xxx=0;

   TFT_SEND_CMD(0x2a);    //Column address set
  TFT_SEND_DATA(x>>8);    //start column
  TFT_SEND_DATA(x);
  x=x+15;
  TFT_SEND_DATA(x>>8);    //end column
  TFT_SEND_DATA(x);

  TFT_SEND_CMD(0x2b);     //Row address set
  TFT_SEND_DATA(y>>8);    //start row
  TFT_SEND_DATA(y); 
  y=y+15;
  TFT_SEND_DATA(y>>8);    //end row
  TFT_SEND_DATA(y);
    TFT_SEND_CMD(0x2C);     //Memory write
    
    
  for(column=0;column<32;column++)  //column loop
          {
        temp=chines_word[  word_serial_number ][xxx];
        for(tm=0;tm<8;tm++)
        {
        if(temp&0x01)
          {
			  TFT_SEND_DATA(color>>8);
			   TFT_SEND_DATA(color);
          }
        else 
          {
			  TFT_SEND_DATA(0XFF);
			  TFT_SEND_DATA(0XFF);
          }
          temp>>=1;
        }
        xxx++;
          
      }
}

void Picture_Display(const unsigned char *ptr_pic)
{
    unsigned long  number;
	unsigned int Ppdata;
	TFT_SET_ADD(20,20,139,140);
	for(number=0;number<PIC_NUM;number++)	
          {
			Ppdata=*ptr_pic++;
            TFT_SEND_DATA(Ppdata);
          }
  }
  void setup() {

	IO_init();
	TFT_BL_1;
	TFT_Init();
}
void loop()
{ 

	TFT_Clear(RED);
	delay(1000);
	TFT_Clear(GREEN);
	delay(1000);
	TFT_Clear(BLUE);
	delay(1000);
	TFT_Clear(BLACK);
	//Picture_Display(&picture_tab[0]);
	delay(1000);
    display_char16_16(20,160,BLUE,0);
	display_char16_16(36,160,GREEN,1);
	display_char16_16(60,160,RED,2);
	display_char16_16(76,160,BLUE,3);
	display_char16_16(92,160,GREEN,4);
	display_char16_16(118,160,BLUE,5);
	display_char16_16(134,160,RED,6);
	delay(2000);

}







