OVERVIEW;
DEFINITIONS 'show' FILE 'app/controllers/greetings_controller.rb';
DEFINITIONS 'compose' FILE 'app/services/greeting_service.rb';
CALLS FROM 'show' FILE 'app/controllers/greetings_controller.rb';
CALLS TO 'GreetingService.compose';
TRACE PARAMETER 'name' IN 'show' FILE 'app/controllers/greetings_controller.rb' TO 'format_message';
TRACE PARAMETER 'greeting' IN 'show' FILE 'app/controllers/greetings_controller.rb' TO 'format_message';
