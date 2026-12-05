#include <stdio.h>
#include <stdlib.h>

#define MAC

#ifdef MAC
#include <unistd.h>
#else
#include <Windows.h>
#include "rs232.h"
#include <conio.h>
#endif

#include "serial.h"

#define bdrate 115200               /* 115200 baud */

void SendCommands (char *buffer );

struct StrokePoint
{
    float x; // X coordinate of the stroke point
    float y; // Y coordinate of the stroke point
    int pen; // Pen state: 0 for pen up, 1 for pen down
};

struct Shape
{
    char name[64];
    int point_count;
    struct StrokePoint *points;
};

struct ShapeLibrary
{
    int shape_count;
    struct Shape *shapes;
};

int read_name_and_count(FILE *file, char name[], int capacity, int *count)
{
    char line[128];
    int position = 0;
    int name_length = 0;
    int digits = 0;
    int value = 0;

    if (fgets(line, 128, file) == NULL) {
        return 1;
    }

    while (line[position] == ' ' || line[position] == '\t') {
        position++;
    }

    while (line[position] != ' ' && line[position] != '\t' &&
           line[position] != '\n' && line[position] != '\r' &&
           line[position] != '\0') {
        if (name_length == capacity - 1) {
            return 1;
        }
        name[name_length] = line[position];
        name_length++;
        position++;
    }
    name[name_length] = '\0';

    if (name_length == 0 ||
        (line[position] != ' ' && line[position] != '\t')) {
        return 1;
    }

    while (line[position] == ' ' || line[position] == '\t') {
        position++;
    }

    while (line[position] >= '0' && line[position] <= '9') {
        if (digits == 9) {
            return 1;
        }
        value = value * 10 + (line[position] - '0');
        digits++;
        position++;
    }

    while (line[position] == ' ' || line[position] == '\t' ||
           line[position] == '\r') {
        position++;
    }

    if (value <= 0 ||
        (line[position] != '\n' && (line[position] != '\0' || !feof(file)))) {
        return 1;
    }

    *count = value;
    return 0;
}

void free_shapes(struct ShapeLibrary *library)
{
    for (int i = 0; i < library->shape_count; i++) {
        free(library->shapes[i].points);
    }
    free(library->shapes);
    library->shapes = NULL;
    library->shape_count = 0;
}

int read_shape(FILE *file, struct Shape *shape)
{
    if (read_name_and_count(file, shape->name, 64, &shape->point_count) != 0) {
        return 1;
    }

    shape->points = calloc(shape->point_count, sizeof(struct StrokePoint));
    if (shape->points == NULL) {
        return 1;
    }

    for (int i = 0; i < shape->point_count; i++) {
        struct StrokePoint *point = &shape->points[i];

        if (fscanf(file, "%f %f %d", &point->x, &point->y, &point->pen) != 3) {
            return 1;
        }
        if (point->pen != 0 && point->pen != 1) {
            return 1;
        }

        int next = fgetc(file);
        while (next == ' ' || next == '\t' || next == '\r') {
            next = fgetc(file);
        }
        if (next != '\n' && !feof(file)) {
            return 1;
        }
    }

    return 0;
}

int load_shapes(char filename[], struct ShapeLibrary *library)
{
    char header[64];
    int declared_count;

    library->shape_count = 0;
    library->shapes = NULL;

    FILE *file = fopen(filename, "r");
    if (file == NULL) {
        printf("Could not open %s\n", filename);
        return 1;
    }

    if (read_name_and_count(file, header, 64, &declared_count) != 0 ||
        strcmp(header, "NumShapes") != 0) {
        fclose(file);
        printf("Invalid NumShapes header\n");
        return 1;
    }

    library->shapes = calloc(declared_count, sizeof(struct Shape));
    if (library->shapes == NULL) {
        fclose(file);
        printf("Could not allocate the shape library\n");
        return 1;
    }

    for (int i = 0; i < declared_count; i++) {
        struct Shape *shape = &library->shapes[i];
        shape->points = NULL;
        library->shape_count++;

        if (read_shape(file, shape) != 0) {
            fclose(file);
            free_shapes(library);
            printf("Could not load shape %d\n", i + 1);
            return 1;
        }
    }

    fclose(file);
    return 0;
}
// Function to draw a shape using the G-code
void draw_shape(struct Shape *shape, float origin_x, float origin_y, float scale)
{
    char buffer[100];
    int pen_down = 0;

    sprintf(buffer, "G0 X%.3f Y%.3f\n", origin_x, origin_y);
    SendCommands(buffer);

    for (int i = 0; i < shape->point_count; i++) {
        struct StrokePoint *point = &shape->points[i];
        float x = origin_x + point->x * scale;
        float y = origin_y + point->y * scale;

        if (point->pen != pen_down) {
            sprintf(buffer, "S%d\n", point->pen * 1000);
            SendCommands(buffer);
            pen_down = point->pen;
        }

        sprintf(buffer, "G%d X%.3f Y%.3f\n", point->pen, x, y);
        SendCommands(buffer);
    }

    if (pen_down == 1) {
        sprintf(buffer, "S0\n");
        SendCommands(buffer);
    }
}

// Function to define the size of shapes and where to start drawing
void draw_shape_in_cell(struct Shape *shape, float board_size, int column, int row)
{
    struct StrokePoint *points = shape->points;
    int count = shape->point_count;
    float min_x = 0;
    float max_x = 0;
    float min_y = 0;
    float max_y = 0;
    int bounds_set = 0;

    // If the first move draws a line, it starts at the local origin.
    if (count > 0) {
        if (points[0].pen == 1) {
            bounds_set = 1;
        }
    }

    for (int i = 0; i < count; i++) {
        float x = points[i].x;
        float y = points[i].y;
        int pen = points[i].pen;
        int starts_line = 0;

        // Check that the next point exists before reading it.
        if (i + 1 < count) {
            if (points[i + 1].pen == 1) {
                starts_line = 1;
            }
        }

        if (pen == 1 || starts_line) {
            if (!bounds_set) {
                min_x = x;
                max_x = x;
                min_y = y;
                max_y = y;
                bounds_set = 1;
            }

            if (x < min_x) {
                min_x = x;
            }
            if (x > max_x) {
                max_x = x;
            }
            if (y < min_y) {
                min_y = y;
            }
            if (y > max_y) {
                max_y = y;
            }
        }
    }

    float width = max_x - min_x;
    float height = max_y - min_y;
    float longest_side = width;

    if (height > longest_side) {
        longest_side = height;
    }
    if (longest_side <= 0) {
        printf("Shape has no drawable size\n");
        return;
    }

    float cell_size = board_size / 3;
    float margin = 2;
    float scale = (cell_size - 2 * margin) / longest_side;

    float centre_x = (column - 1) * cell_size + cell_size / 2;
    float centre_y = -board_size + (row - 1) * cell_size + cell_size / 2;

    float origin_x = centre_x - (min_x + max_x) / 2 * scale;
    float origin_y = centre_y - (min_y + max_y) / 2 * scale;

    draw_shape(shape, origin_x, origin_y, scale);
}

//x1,y1 is the starting point, x2,y2 is the ending point of the line
void draw_line(float x1, float y1, float x2, float y2)
{
    char buffer[100];

    sprintf(buffer, "G0 X%.3f Y%.3f\n", x1, y1);
    SendCommands(buffer);

    sprintf(buffer, "S1000\n");
    SendCommands(buffer);

    sprintf(buffer, "G1 X%.3f Y%.3f\n", x2, y2);
    SendCommands(buffer);

    sprintf(buffer, "S0\n");
    SendCommands(buffer);
}

// Function to draw the grid lines 
void draw_grid(float board_size)
{
    float cell_size = board_size / 3;

    for (int i = 1; i <= 2; i++) {
        float offset = i * cell_size;
        draw_line(0, -offset, board_size, -offset);
        draw_line(offset, 0, offset, -board_size);
    }
}

int finish_input_line(void)
{
    int valid = 1;
    int ch = getchar();
    while (ch != '\n' && ch != EOF) {
        if (ch != ' ' && ch != '\t' && ch != '\r') {
            valid = 0;
        }
        ch = getchar();
    }

    return valid;
}

int read_board_size(float *board_size)
{
    while (1) {
        printf("Enter board size in mm (30 < size < 100): ");
        int result = scanf("%f", board_size);

        if (result == EOF) {
            return 1;
        }

        int valid = finish_input_line();
        if (result == 1 && valid && *board_size > 30 && *board_size < 100) {
            return 0;
        }
        printf("Enter a Number greater than 30 and less than 100.\n");
    }
}

struct Shape *choose_shape(struct ShapeLibrary *library, int player,struct Shape *other_shape)

{
    char name[65];

    while (1) {
        printf("Player %d, enter a shape name: ", player);
        if (fgets(name, sizeof(name), stdin) == NULL) {
            return NULL;
        }

        int i = 0;
        while (name[i] != '\n' && name[i] != '\0') {
               i++;
        }

        if (name[i] == '\0') {
            finish_input_line();
            printf("Enter one shape name from the list.\n");
            continue;
        }

        name[i] = '\0';
        struct Shape *shape = NULL;

        for (int j = 0; j < library->shape_count; j++) {
            if (strcmp(library->shapes[j].name, name) == 0) {
                shape = &library->shapes[j];
                break;
            }
        }

        if (shape == NULL) {
            printf("Shape not found. Use the name shown in the list.\n");
        } else if (shape == other_shape) {
            printf("That shape is already taken. Choose a different one.\n");
        } else {
            return shape;
        }
    }
}

int read_coordinate(char prompt[])
{
    while (1) {
        printf("%s", prompt);
        int ch = getchar();

        while (ch == ' ' || ch == '\t') {
            ch = getchar();
        }

        if (ch == EOF) {
            return 0;
        }

        if (ch != '\n') {
            int valid = finish_input_line();
            if (valid && ch >= '1' && ch <= '3') {
                return ch - '0';
            }
        }

        printf("Enter 1, 2 or 3.\n");
    }
}

//win or lose line drawing function, returns 1 if a winning line is drawn, otherwise returns 0
int draw_winning_line(int board[3][3], int player, float board_size)
{
    float cell = board_size / 3;

    for (int i = 0; i < 3; i++) {
        if (board[i][0] == player && board[i][1] == player &&
            board[i][2] == player) {
            float y = -board_size + (i + 0.5f) * cell;
            draw_line(0, y, board_size, y);
            return 1;
        }

        if (board[0][i] == player && board[1][i] == player &&
            board[2][i] == player) {
            float x = (i + 0.5f) * cell;
            draw_line(x, -board_size, x, 0);
            return 1;
        }
    }

    if (board[0][0] == player && board[1][1] == player &&
        board[2][2] == player) {
        draw_line(0, -board_size, board_size, 0);
        return 1;
    }

    if (board[0][2] == player && board[1][1] == player &&
        board[2][0] == player) {
        draw_line(board_size, -board_size, 0, 0);
        return 1;
    }

    return 0;
}

int main()
{
    char buffer[100];

    struct ShapeLibrary library;
    if (load_shapes("test.txt", &library) != 0) {
        return 1;
    }

    printf("Number of shapes: %d\n", library.shape_count);
    int total_points = 0;
    for (int i = 0; i < library.shape_count; i++) {
        printf("Shape %d: %s, points: %d\n", i + 1,
               library.shapes[i].name, library.shapes[i].point_count);
        total_points += library.shapes[i].point_count;
    }
    printf("Total stroke points: %d\n", total_points);

    if (library.shape_count < 2) {
        printf("At least two shapes are required.\n");
        free_shapes(&library);
        return 1;
    }

    float board_size;
    if (read_board_size(&board_size) != 0) {
        free_shapes(&library);
        return 1;
    }

    struct Shape *player1 = choose_shape(&library, 1, NULL);
    if (player1 == NULL) {
        free_shapes(&library);
        return 1;
    }

    struct Shape *player2 = choose_shape(&library, 2, player1);
    if (player2 == NULL) {
        free_shapes(&library);
        return 1;
    }

    // If we cannot open the port then give up immediatly
    if ( CanRS232PortBeOpened() == -1 )
    {
        printf ("\nUnable to open the COM port (specified in serial.h) ");
        free_shapes(&library);
        exit (0);
    }

    // Time to wake up the robot
    printf ("\nAbout to wake up the robot\n");

    // We do this by sending a new-line
    sprintf (buffer, "\n");
    // printf ("Buffer to send: %s", buffer); // For diagnostic purposes only, normally comment out
    PrintBuffer (&buffer[0]);
    #ifdef MAC
    sleep(0.1);
    #else
    Sleep(100);
    #endif


    // This is a special case - we wait  until we see a dollar ($)
    WaitForDollar();

    printf ("\nThe robot is now ready to draw\n");

    //These commands get the robot into 'ready to draw mode' and need to be sent before any writing commands
    sprintf (buffer, "G1 X0 Y0 F1000\n");
    SendCommands(buffer);
    sprintf (buffer, "M3\n");
    SendCommands(buffer);
    sprintf (buffer, "S0\n");
    SendCommands(buffer);

    // These are sample commands to draw out some information 
    // This is the section that you will replace with your own code
    draw_grid(board_size);
    int board[3][3] = {0};
    int player = 1;
    int moves = 0;

    while (moves < 9) {
        printf("\nPlayer %d\n", player);

        int column = read_coordinate("Column (1-3): ");
        if (column == 0) {
            break;
        }

        int row = read_coordinate("Row (1-3): ");
        if (row == 0) {
            break;
        }

        if (board[row - 1][column - 1] != 0) {
            printf("That cell is occupied. Choose another cell.\n");
            continue;
        }

        if (player == 1) {
            draw_shape_in_cell(player1, board_size, column, row);
        } else {
            draw_shape_in_cell(player2, board_size, column, row);
        }

                board[row - 1][column - 1] = player;
                moves++;

        if (draw_winning_line(board, player, board_size)) {
            printf("Player %d wins!\n", player);
            break;
        }

        if (moves == 9) {
            printf("The game is a draw.\n");
            break;
        }

        if (player == 1) {
            player = 2;
        } 
        else {
            player = 1;
        }
    }
        
    sprintf(buffer, "G0 X0 Y0\n");
    SendCommands(buffer);
    free_shapes(&library);
    // End of sample g-code
    
    // Before we exit the program we need to close the COM port
    CloseRS232Port();
    printf("Com port now closed\n");

    return (0);
}

// Send the data to the robot - note in 'PC' mode you need to hit space twice
// as the dummy 'WaitForReply' has a getch() within the function.
void SendCommands (char *buffer )
{
    // printf ("Buffer to send: %s", buffer); // For diagnostic purposes only, normally comment out
    PrintBuffer (&buffer[0]);
    WaitForReply();
    #ifdef MAC
    sleep(0.1);
    #else
    Sleep(100); // Can omit this when using the writing robot but has minimal effect
    #endif
}
