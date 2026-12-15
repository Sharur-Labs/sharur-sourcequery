class GreetingsController < ApplicationController
  def show(name: params[:name], greeting: "Hello")
    recipient = name
    message = GreetingService.compose recipient, greeting: greeting
    render plain: message
  end
end
