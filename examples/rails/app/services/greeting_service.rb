class GreetingService
  def self.compose(recipient, greeting:)
    format_message recipient, greeting: greeting
  end

  def self.format_message(name, greeting:)
    "#{greeting}, #{name}!"
  end
end
